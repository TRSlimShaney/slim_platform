/* chd.c - a file copied out of the player's arcade disk image (MAME's .chd), for the games whose
 * arcade data the port can use: Hydro's HT.R2 out of hydro.chd (its textures and sounds,
 * port_hydro/glue/hqtex.c and arcsnd.c), Offroad's GD3.R2 out of offrthnd.chd (its sounds,
 * port_offroad/glue/arcsnd_port.c). The game names the image, the file and its SHA-256
 * (port_ChdSetFile).
 *
 * The data is a file on the cabinet's hard disk. Players have that disk as MAME's .chd, not as the
 * file, so the port copies the file out itself, once, into the game folder: at start-up when the
 * command line names the image (--arcade-chd FILE: port_ChdExtract), or on a thread of its own
 * while the dialog shows its progress (port_ChdInit, port_ChdOffer, port_ChdStart,
 * port_ChdProgress: menu_chd.c's, over a game's attract mode).
 *
 * The image (the Hydro project's docs/arcade.md, "Disk layout"; Offroad's is the same kind): a CHD
 * v5 hard disk of 512-byte sectors, read through libchdr (cmake/deps.cmake, BSD 3-clause). Its
 * MBR's first FAT16 partition with the file in its root directory is used. Only what a FAT reader
 * needs is read: the partition table, the boot sector's BPB, the root directory, the FAT and the
 * file's clusters. The copy is written to <file>.part and renamed when complete, and its size is
 * the directory entry's. Its SHA-256 is compared with the one the port was made with; a different
 * one is reported but kept (each game checks what it takes from the file as it uses it).
 *
 * Normal C conventions; the interface (port_chd.h) is __cdecl for the games' sides.
 */

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <bcrypt.h>

#include <libchdr/chd.h>

#include "port_chd.h"

/* what the game copies (port_ChdSetFile) */
static char s_chdName[64] = "arcade.chd";  /* the image's name in the game folder */
static char s_fileName[16];                /* the file on the disk, as the game folder gets it */
static char s_name83[11];                  /* the same as a FAT directory entry has it */
static char s_sha256[65];

void __cdecl port_ChdSetFile(const char *chdName, const char *fileName, const char *sha256)
{
    const char *dot = strchr(fileName, '.');
    int i, n;

    snprintf(s_chdName, sizeof(s_chdName), "%s", chdName);
    snprintf(s_fileName, sizeof(s_fileName), "%s", fileName);
    snprintf(s_sha256, sizeof(s_sha256), "%s", sha256 ? sha256 : "");
    memset(s_name83, ' ', sizeof(s_name83));
    n = dot ? (int)(dot - fileName) : (int)strlen(fileName);
    for (i = 0; i < n && i < 8; i++)
        s_name83[i] = (char)toupper((unsigned char)fileName[i]);
    for (i = 0; dot && dot[1 + i] && i < 3; i++)
        s_name83[8 + i] = (char)toupper((unsigned char)dot[1 + i]);
}

typedef struct Disk {
    chd_file *chd;
    uint32_t hunkBytes, hunks;
    uint8_t *hunk;
    uint32_t cached;   /* the hunk in `hunk`, or ~0 */
} Disk;

static int disk_Read(Disk *d, uint64_t pos, void *out, uint32_t len)
{
    uint8_t *dst = out;
    while (len) {
        uint32_t n = (uint32_t)(pos / d->hunkBytes), off = (uint32_t)(pos % d->hunkBytes);
        uint32_t take = d->hunkBytes - off < len ? d->hunkBytes - off : len;
        if (n >= d->hunks)
            return 0;
        if (n != d->cached) {
            chd_error err = chd_read(d->chd, n, d->hunk);
            if (err != CHDERR_NONE) {
                fprintf(stderr, "port: %s: hunk %u: %s\n", s_chdName, n, chd_error_string(err));
                d->cached = ~0u;
                return 0;
            }
            d->cached = n;
        }
        memcpy(dst, d->hunk + off, take);
        dst += take;
        pos += take;
        len -= take;
    }
    return 1;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* The FAT16 volume that starts at sector `lba`, and the file in its root directory: its first
   cluster and size. */
typedef struct Fat {
    uint64_t base;          /* the partition's first byte */
    uint32_t bps, spc;      /* bytes a sector, sectors a cluster */
    uint64_t fat, root, data;  /* byte offsets from base */
    uint32_t rootBytes, clusters;
} Fat;

static int fat_Open(Disk *d, uint32_t lba, Fat *f)
{
    uint8_t bs[512];
    uint32_t reserved, nfats, fatSize, rootEntries, total;
    f->base = (uint64_t)lba * 512;
    if (!disk_Read(d, f->base, bs, sizeof(bs)) || bs[510] != 0x55 || bs[511] != 0xAA)
        return 0;
    f->bps = rd16(bs + 11);
    f->spc = bs[13];
    reserved = rd16(bs + 14);
    nfats = bs[16];
    rootEntries = rd16(bs + 17);
    total = rd16(bs + 19) ? rd16(bs + 19) : rd32(bs + 32);
    fatSize = rd16(bs + 22);
    if (f->bps != 512 || !f->spc || !nfats || !fatSize || !rootEntries)
        return 0;  /* not FAT12/16 (FAT32 has no fixed root directory) */
    f->fat = (uint64_t)reserved * f->bps;
    f->root = f->fat + (uint64_t)nfats * fatSize * f->bps;
    f->rootBytes = rootEntries * 32;
    f->data = f->root + (f->rootBytes + f->bps - 1) / f->bps * f->bps;
    f->clusters = (uint32_t)((total - f->data / f->bps) / f->spc);
    return f->clusters >= 4085;  /* FAT16, as the arcade's partitions are */
}

static int fat_FindRoot(Disk *d, const Fat *f, const char name83[11], uint32_t *cluster, uint32_t *size)
{
    uint8_t e[32];
    uint32_t i;
    for (i = 0; i < f->rootBytes; i += 32) {
        if (!disk_Read(d, f->base + f->root + i, e, 32) || e[0] == 0)
            return 0;
        if (e[0] != 0xE5 && !(e[11] & 0x18) && !memcmp(e, name83, 11)) {
            *cluster = rd16(e + 26);
            *size = rd32(e + 28);
            return 1;
        }
    }
    return 0;
}

static void hex(const uint8_t *b, int n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) {
        out[2 * i] = digits[b[i] >> 4];
        out[2 * i + 1] = digits[b[i] & 15];
    }
    out[2 * n] = 0;
}

/* the copy's progress, 0-100, for the dialog (written by the copying thread) */
static volatile LONG s_progress;

static int extract(const char *chdPath, const char *outPath)
{
    Disk d = { 0 };
    Fat f;
    uint8_t mbr[512], *cluster = NULL;
    uint32_t first, size, clus, left, clusterBytes, done = 0, lastTenth = 0;
    char part[MAX_PATH + 8], digest[65];
    FILE *out = NULL;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t sum[32];
    int i, found = 0, ok = 0;
    chd_error err;

    err = chd_open(chdPath, CHD_OPEN_READ, NULL, &d.chd);
    if (err != CHDERR_NONE) {
        fprintf(stderr, "port: %s: %s\n", chdPath, chd_error_string(err));
        return 0;
    }
    d.hunkBytes = chd_get_header(d.chd)->hunkbytes;
    d.hunks = chd_get_header(d.chd)->totalhunks;
    d.cached = ~0u;
    d.hunk = malloc(d.hunkBytes);
    if (!d.hunk || !disk_Read(&d, 0, mbr, sizeof(mbr)) || mbr[510] != 0x55 || mbr[511] != 0xAA) {
        fprintf(stderr, "port: %s: not a hard disk image with a partition table\n", chdPath);
        goto done;
    }
    /* The primary partitions, for the first FAT16 volume with the file in its root. */
    for (i = 0; i < 4 && !found; i++) {
        const uint8_t *p = mbr + 0x1BE + 16 * i;
        if ((p[4] == 0x04 || p[4] == 0x06 || p[4] == 0x0E) && fat_Open(&d, rd32(p + 8), &f))
            found = fat_FindRoot(&d, &f, s_name83, &first, &size);
    }
    if (!found) {
        fprintf(stderr, "port: %s: no %s on the disk (not this game's arcade disk?)\n", chdPath, s_fileName);
        goto done;
    }

    printf("port: copying the arcade's %s (%u MB) out of %s, once...\n", s_fileName, size >> 20, chdPath);
    fflush(stdout);
    snprintf(part, sizeof(part), "%s.part", outPath);
    out = fopen(part, "wb");
    clusterBytes = f.spc * f.bps;
    cluster = malloc(clusterBytes);
    if (!out || !cluster) {
        fprintf(stderr, "port: can't write %s\n", part);
        goto done;
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0
        || BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) != 0)
        hash = NULL;
    for (clus = first, left = size; left; ) {
        uint32_t take = left < clusterBytes ? left : clusterBytes;
        uint8_t next[2];
        if (clus < 2 || clus - 2 >= f.clusters
            || !disk_Read(&d, f.base + f.data + (uint64_t)(clus - 2) * clusterBytes, cluster, take)
            || fwrite(cluster, 1, take, out) != take) {
            fprintf(stderr, "port: the copy of %s failed at byte %u\n", s_fileName, done);
            goto done;
        }
        if (hash)
            BCryptHashData(hash, cluster, take, 0);
        left -= take;
        done += take;
        if (done / (size / 10 + 1) != lastTenth) {
            lastTenth = done / (size / 10 + 1);
            printf("port:   %u%%\n", lastTenth * 10);
            fflush(stdout);
        }
        InterlockedExchange(&s_progress, (LONG)((uint64_t)done * 100 / size));
        if (left) {
            if (!disk_Read(&d, f.base + f.fat + (uint64_t)clus * 2, next, 2))
                goto done;
            clus = rd16(next);
        }
    }
    if (fclose(out) != 0) {
        out = NULL;
        fprintf(stderr, "port: can't write %s (disk full?)\n", part);
        goto done;
    }
    out = NULL;
    if (!MoveFileExA(part, outPath, MOVEFILE_REPLACE_EXISTING)) {
        fprintf(stderr, "port: can't rename %s to %s\n", part, outPath);
        goto done;
    }
    ok = 1;
    if (hash && BCryptFinishHash(hash, sum, sizeof(sum), 0) == 0) {
        hex(sum, 32, digest);
        if (s_sha256[0] && strcmp(digest, s_sha256))
            printf("port: note: this %s isn't the one the port was made with (SHA-256 %s);\n"
                   "port: what the game takes from it is still checked as it's used\n", s_fileName, digest);
    }
    printf("port: wrote %s\n", outPath);

done:
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    if (out) {
        fclose(out);
        DeleteFileA(part);
    }
    free(cluster);
    free(d.hunk);
    chd_close(d.chd);
    return ok;
}

int __cdecl port_ChdExtract(const char *chdPath, const char *outPath)
{
    return extract(chdPath, outPath);
}

/* The start-up dialog's side (port_chd.h). */
static char s_chdPath[MAX_PATH + 16], s_r2Path[MAX_PATH + 16];
static int s_offer;  /* the image without the file, not yet offered this run */
static int s_ask = 1;  /* the chd-ask setting */
static volatile LONG s_state;  /* 0 idle, 1 copying, 2 copied, 3 failed */

static int exists(const char *path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

void __cdecl port_ChdInit(const char *gameDir, int offer)
{
    snprintf(s_chdPath, sizeof(s_chdPath), "%s\\%s", gameDir, s_chdName);
    snprintf(s_r2Path, sizeof(s_r2Path), "%s\\%s", gameDir, s_fileName);
    s_offer = offer && exists(s_chdPath) && !exists(s_r2Path);
    if (s_offer && s_ask)
        printf("port: %s without %s: the game offers to copy it out\n", s_chdPath, s_fileName);
}

void __cdecl port_ChdSetAsk(int on)
{
    s_ask = on;
}

int __cdecl port_ChdOffer(void)
{
    int offer = s_offer && s_ask;

    s_offer = 0;
    return offer;
}

static DWORD WINAPI copy_thread(LPVOID unused)
{
    (void)unused;
    InterlockedExchange(&s_state, extract(s_chdPath, s_r2Path) ? 2 : 3);
    return 0;
}

void __cdecl port_ChdStart(void)
{
    HANDLE thread;

    if (s_state == 1)
        return;
    InterlockedExchange(&s_progress, 0);
    InterlockedExchange(&s_state, 1);
    thread = CreateThread(NULL, 0, copy_thread, NULL, 0, NULL);
    if (thread == NULL) {
        fprintf(stderr, "port: can't start the copy of %s\n", s_fileName);
        InterlockedExchange(&s_state, 3);
        return;
    }
    CloseHandle(thread);
}

int __cdecl port_ChdProgress(void)
{
    switch (s_state) {
    case 2:
        return PORT_CHD_DONE;
    case 3:
        return PORT_CHD_FAILED;
    }
    return (int)s_progress;
}
