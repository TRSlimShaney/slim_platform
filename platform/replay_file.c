/* replay_file.c - the port's own: replays' files, and a replay's snapshots packed small
 * (platform/include/port_replay.h; docs/port.md, "Replays").
 *
 * A race recorded (replay_port.c) is a file in replays\ in the game folder, named for when it was
 * made (YYYYMMDD-HHMMSS.htr, the extension the game's SCALEFX_REPLAY_EXT, three letters): its header (RpHeader, as it is, so that the REPLAYS page reads only
 * that), then the body packed as one zstd frame. The last g_portReplayKeep races are kept (the
 * replays setting); one kept for good (KEEP on the REPLAYS page) is renamed ...-kept.htr and never
 * pruned, and neither is one of a track's RP_BEST fastest finishes (this machine's boat's finish
 * time, the header's), whatever the setting: they don't count towards its number. A faster one
 * pushes the slowest of them back among the recent races, where the setting's count prunes it.
 *
 * A replay's rewind keeps the game's memory every two seconds (about 14 MB as taken): the first
 * (the race's start) as it is, and each one after as its difference from that one (XOR: most of
 * the memory, the track's and the boats' data, doesn't change in a race), packed by a thread of
 * its own at zstd's fastest level, so the frame that takes it only copies it, and they all fit a
 * 32-bit process (RP_PACK_BUDGET at most; past it no more are kept, and going back stops at the
 * last one kept).
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zstd.h>

#include "port_replay.h"
#include "scalefx_game.h"  /* SCALEFX_REPLAY_MAGIC, SCALEFX_REPLAY_EXT */

#define RP_PACK_SLOTS 4096
#define RP_PACK_BUDGET (400u << 20)
#define RP_LIST_MAX 4096  /* replays looked at in the folder */

static char s_dir[MAX_PATH];  /* the replays folder, "" none */
static char s_path[MAX_PATH + 64];
static char s_last[64];       /* the last race's file */

static int name_Kept(const char *name)
{
    size_t n = strlen(name);

    return n > 9 && !_stricmp(name + n - 9, "-kept." SCALEFX_REPLAY_EXT);
}

void __cdecl port_ReplayFileInit(const char *gameDir)
{
    snprintf(s_dir, sizeof(s_dir), "%s\\replays", gameDir);
    CreateDirectoryA(s_dir, NULL);
}

const char *__cdecl port_ReplayFilePath(const char *file)
{
    snprintf(s_path, sizeof(s_path), "%s\\%s", s_dir, file);
    return s_path;
}

const char *__cdecl port_ReplayFileLast(void)
{
    return s_last;
}

static int head_Newer(const RpHeader *a, const RpHeader *b)
{
    const uint16_t *x = &a->year, *y = &b->year;
    int i;

    for (i = 0; i < 6; i++) {
        if (x[i] != y[i])
            return x[i] > y[i];
    }
    return 0;
}

static int head_Read(const char *path, RpHeader *h)
{
    FILE *f = fopen(path, "rb");
    int ok;

    if (f == NULL)
        return 0;
    ok = fread(h, sizeof(*h), 1, f) == 1 && h->magic == SCALEFX_REPLAY_MAGIC && h->format >= RP_FORMAT_OLDEST
         && h->format <= RP_FORMAT;
    fclose(f);
    return ok;
}

static int entry_Finished(const RpEntry *e)
{
    return e->h.finishTime > 0.0f;
}

/* a before b among a track's times: the faster, and of two the same, the older (it got there
   first), then by name so that the order is total */
static int entry_Faster(const RpEntry *a, const RpEntry *b)
{
    if (a->h.finishTime != b->h.finishTime)
        return a->h.finishTime < b->h.finishTime;
    if (head_Newer(&a->h, &b->h) != head_Newer(&b->h, &a->h))
        return head_Newer(&b->h, &a->h);
    return strcmp(a->file, b->file) < 0;
}

static int entry_NewestFirst(const void *a, const void *b)
{
    const RpEntry *x = (const RpEntry *)a, *y = (const RpEntry *)b;

    if (head_Newer(&x->h, &y->h))
        return -1;
    if (head_Newer(&y->h, &x->h))
        return 1;
    return strcmp(x->file, y->file);
}

/* every replay in the folder, newest first, each track's RP_BEST fastest finishes marked */
static RpEntry s_all[RP_LIST_MAX];

static int list_All(void)
{
    WIN32_FIND_DATAA fd;
    HANDLE find;
    int n = 0, i, j, faster;

    if (!s_dir[0])
        return 0;
    find = FindFirstFileA(port_ReplayFilePath("*." SCALEFX_REPLAY_EXT), &fd);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    do {
        RpEntry *e = &s_all[n];

        if (strlen(fd.cFileName) >= sizeof(e->file) || !head_Read(port_ReplayFilePath(fd.cFileName), &e->h))
            continue;
        snprintf(e->file, sizeof(e->file), "%s", fd.cFileName);
        e->kept = name_Kept(fd.cFileName);
        e->best = 0;
        n++;
    } while (n < RP_LIST_MAX && FindNextFileA(find, &fd));
    FindClose(find);
    qsort(s_all, n, sizeof(RpEntry), entry_NewestFirst);
    for (i = 0; i < n; i++) {
        if (!entry_Finished(&s_all[i]))
            continue;
        for (j = 0, faster = 0; j < n && faster < RP_BEST; j++) {
            if (j != i && s_all[j].h.track == s_all[i].h.track && entry_Finished(&s_all[j])
                && entry_Faster(&s_all[j], &s_all[i]))
                faster++;
        }
        s_all[i].best = faster < RP_BEST;
    }
    return n;
}

/* newest first */
int __cdecl port_ReplayFileList(RpEntry *out, int max)
{
    int n = list_All();

    if (n > max)
        n = max;
    memcpy(out, s_all, (size_t)n * sizeof(RpEntry));
    return n;
}

/* one track's: its finishes fastest first, then those not finished, newest first */
int __cdecl port_ReplayFileListTrack(RpEntry *out, int max, int track)
{
    int n = list_All(), i, j, got = 0;

    if (max <= 0)
        return 0;
    for (i = 0; i < n; i++) {
        RpEntry *e = &s_all[i];

        if (e->h.track != track)
            continue;
        /* its place: after the finishes faster than it (a finish), or after every finish and the
           newer ones not finished (s_all is newest first); past max the last drops off */
        for (j = got; j > 0; j--) {
            const RpEntry *p = &out[j - 1];

            if (!entry_Finished(e) || (entry_Finished(p) && !entry_Faster(e, p)))
                break;
        }
        if (j >= max)
            continue;
        if (got == max)
            got--;
        memmove(&out[j + 1], &out[j], (size_t)(got - j) * sizeof(RpEntry));
        out[j] = *e;
        got++;
    }
    return got;
}

/* the tracks with replays, in track order */
int __cdecl port_ReplayFileTracks(RpTrack *out, int max)
{
    int n = list_All(), i, j, got = 0;

    for (i = 0; i < n; i++) {
        for (j = 0; j < got && out[j].track < s_all[i].h.track; j++)
            ;
        if (j < got && out[j].track == s_all[i].h.track) {
            out[j].count++;
            continue;
        }
        if (got == max)
            continue;
        memmove(&out[j + 1], &out[j], (size_t)(got - j) * sizeof(RpTrack));
        out[j].track = s_all[i].h.track;
        out[j].count = 1;
        snprintf(out[j].name, sizeof(out[j].name), "%s", s_all[i].h.trackName);
        got++;
    }
    return got;
}

/* the oldest races past the setting's number deleted: not those kept for good, nor a track's
   RP_BEST fastest, which don't count towards it either */
static void files_Prune(void)
{
    int n = list_All(), i, have = 0;

    for (i = 0; i < n; i++) {
        if (s_all[i].kept || s_all[i].best)
            continue;
        if (++have > g_portReplayKeep) {
            DeleteFileA(port_ReplayFilePath(s_all[i].file));
            printf("port: replay: %s deleted (the replays setting keeps %d, and it isn't one of %s's %d fastest)\n",
                   s_all[i].file, g_portReplayKeep, s_all[i].h.trackName, RP_BEST);
        }
    }
}

int __cdecl port_ReplayFileSave(const RpHeader *head, const void *body)
{
    RpHeader h = *head;
    SYSTEMTIME t;
    size_t cap = ZSTD_compressBound(h.bodyBytes), packed;
    void *buf;
    char name[64], tmp[MAX_PATH + 64];
    FILE *f;
    int ok, n;

    if (!s_dir[0])
        return 0;
    GetLocalTime(&t);
    h.year = t.wYear;
    h.month = t.wMonth;
    h.day = t.wDay;
    h.hour = t.wHour;
    h.minute = t.wMinute;
    h.second = t.wSecond;
    buf = malloc(cap);
    if (buf == NULL)
        return 0;
    packed = ZSTD_compress(buf, cap, body, h.bodyBytes, 9);
    if (ZSTD_isError(packed)) {
        free(buf);
        return 0;
    }
    h.packedBytes = (uint32_t)packed;
    /* the temporary file is this process's own: two copies of the game (a linked test on one machine)
       can save at once */
    snprintf(tmp, sizeof(tmp), "%s\\replay-%lu.tmp", s_dir, (unsigned long)GetCurrentProcessId());
    f = fopen(tmp, "wb");
    ok = f != NULL && fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(buf, packed, 1, f) == 1;
    if (f != NULL && fclose(f) != 0)
        ok = 0;
    free(buf);
    /* named by the time; a name taken in the same second gets -2, -3... (never replaced) */
    for (n = 1; ok && n < 100; n++) {
        if (n == 1)
            snprintf(name, sizeof(name), "%04u%02u%02u-%02u%02u%02u." SCALEFX_REPLAY_EXT, h.year, h.month, h.day,
                     h.hour, h.minute, h.second);
        else
            snprintf(name, sizeof(name), "%04u%02u%02u-%02u%02u%02u-%d." SCALEFX_REPLAY_EXT, h.year, h.month, h.day,
                     h.hour, h.minute, h.second, n);
        if (MoveFileExA(tmp, port_ReplayFilePath(name), 0))
            break;
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)
            ok = 0;
    }
    if (!ok || n == 100) {
        DeleteFileA(tmp);
        printf("port: replay: couldn't write the race into %s\n", s_dir);
        return 0;
    }
    snprintf(s_last, sizeof(s_last), "%s", name);
    printf("port: replay: %s, %s, %s: %u frames, %u bytes (%u unpacked)\n", name, h.trackName, h.boatName, h.frames,
           (unsigned int)(sizeof(h) + packed), h.bodyBytes);
    fflush(stdout);
    files_Prune();
    return 1;
}

void *__cdecl port_ReplayFileLoad(const char *path, RpHeader *h)
{
    FILE *f = fopen(path, "rb");
    void *packed = NULL, *body = NULL;
    size_t got;

    if (f == NULL)
        return NULL;
    if (fread(h, sizeof(*h), 1, f) != 1 || h->magic != SCALEFX_REPLAY_MAGIC || h->format < RP_FORMAT_OLDEST
        || h->format > RP_FORMAT
        || h->packedBytes == 0 || h->packedBytes > (256u << 20) || h->bodyBytes > (256u << 20))
        goto out;
    packed = malloc(h->packedBytes);
    body = malloc(h->bodyBytes);
    if (packed == NULL || body == NULL || fread(packed, h->packedBytes, 1, f) != 1)
        goto bad;
    got = ZSTD_decompress(body, h->bodyBytes, packed, h->packedBytes);
    if (ZSTD_isError(got) || got != h->bodyBytes)
        goto bad;
    goto out;
bad:
    free(body);
    body = NULL;
out:
    free(packed);
    fclose(f);
    return body;
}

int __cdecl port_ReplayFileKeep(const char *file, int keep)
{
    char to[64];
    size_t n = strlen(file);
    char from[MAX_PATH + 64];

    if (n < 5 || n + 6 >= sizeof(to) || name_Kept(file) == (keep != 0))
        return 0;
    if (keep)
        snprintf(to, sizeof(to), "%.*s-kept." SCALEFX_REPLAY_EXT, (int)(n - 4), file);
    else
        snprintf(to, sizeof(to), "%.*s." SCALEFX_REPLAY_EXT, (int)(n - 9), file);
    snprintf(from, sizeof(from), "%s", port_ReplayFilePath(file));
    if (!MoveFileA(from, port_ReplayFilePath(to)))
        return 0;
    if (!strcmp(file, s_last))
        snprintf(s_last, sizeof(s_last), "%s", to);
    printf("port: replay: %s %s\n", to, keep ? "kept for good" : "kept as a recent race again");
    if (!keep)
        files_Prune();
    return 1;
}

/* --- a replay's snapshots ---------------------------------------------------------------- */

typedef struct Pack {
    void *raw;           /* waiting to be packed (taken from the game thread) */
    unsigned int rawBytes;
    void *packed;
    size_t packedBytes;
    int state;           /* 0 none, 1 waiting, 2 packed, 3 not kept, 4 being packed */
    int xored;           /* packed as its difference from s_base */
} Pack;

static Pack s_pack[RP_PACK_SLOTS];
static CRITICAL_SECTION s_packLock;
static CONDITION_VARIABLE s_packWake, s_packDone;
static HANDLE s_packThread;
static size_t s_packTotal;
static unsigned char *s_base;  /* slot 0, as taken: the others are packed as their difference */
static unsigned int s_baseBytes;
static unsigned long long s_packRaw;  /* the ones kept, as taken */
static double s_packMs;
static unsigned int s_packCount;

static void mem_Xor(void *dst, const void *src, unsigned int bytes)
{
    unsigned int *d = (unsigned int *)dst;
    const unsigned int *s = (const unsigned int *)src;
    unsigned int i, n = bytes / 4;

    for (i = 0; i < n; i++)
        d[i] ^= s[i];
    for (i = n * 4; i < bytes; i++)
        ((unsigned char *)dst)[i] ^= ((const unsigned char *)src)[i];
}

static DWORD WINAPI pack_Thread(void *arg)
{
    ZSTD_CCtx *cctx = ZSTD_createCCtx();
    void *work = NULL;
    size_t workCap = 0;

    (void)arg;
    EnterCriticalSection(&s_packLock);
    for (;;) {
        int i;

        for (i = 0; i < RP_PACK_SLOTS && s_pack[i].state != 1; i++)
            ;
        if (i == RP_PACK_SLOTS) {
            SleepConditionVariableCS(&s_packWake, &s_packLock, INFINITE);
            continue;
        }
        {
            void *raw = s_pack[i].raw;
            unsigned int bytes = s_pack[i].rawBytes;
            size_t cap = ZSTD_compressBound(bytes), got;
            void *out;

            s_pack[i].raw = NULL;
            s_pack[i].state = 4;
            s_pack[i].xored = s_base != NULL;
            if (s_base != NULL)
                mem_Xor(raw, s_base, bytes < s_baseBytes ? bytes : s_baseBytes);
            LeaveCriticalSection(&s_packLock);
            LARGE_INTEGER t0, t1, freq;

            QueryPerformanceCounter(&t0);
            /* packed into the thread's own buffer, then copied to one its size: a block this size
               shrunk with realloc keeps its whole address range, and a 32-bit process ran out of
               address space after about 57 of them */
            if (cap > workCap) {
                free(work);
                workCap = cap;
                work = malloc(workCap);
            }
            got = work != NULL && cctx != NULL ? ZSTD_compressCCtx(cctx, work, cap, raw, bytes, 1) : 0;
            out = NULL;
            if (work != NULL && !ZSTD_isError(got) && got > 0) {
                out = malloc(got);
                if (out != NULL)
                    memcpy(out, work, got);
            }
            free(raw);
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&freq);
            EnterCriticalSection(&s_packLock);
            if (s_pack[i].state != 4) {
                free(out);  /* cleared meanwhile (the slot may hold another one now) */
            } else if (out != NULL && s_packTotal + got <= RP_PACK_BUDGET) {
                s_pack[i].packed = out;
                s_pack[i].packedBytes = got;
                s_packTotal += got;
                s_packRaw += bytes;
                s_packMs += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
                s_packCount++;
                s_pack[i].state = 2;
            } else {
                free(out);
                s_pack[i].state = 3;
            }
            WakeAllConditionVariable(&s_packDone);
        }
    }
}

static int pack_Init(void)
{
    if (s_packThread != NULL)
        return 1;
    InitializeCriticalSection(&s_packLock);
    InitializeConditionVariable(&s_packWake);
    InitializeConditionVariable(&s_packDone);
    s_packThread = CreateThread(NULL, 0, pack_Thread, NULL, 0, NULL);
    if (s_packThread == NULL)
        return 0;
    SetThreadPriority(s_packThread, THREAD_PRIORITY_BELOW_NORMAL);
    return 1;
}

void __cdecl port_ReplayPackClear(void)
{
    int i;

    if (s_packThread == NULL)
        return;
    EnterCriticalSection(&s_packLock);
    if (s_packCount)
        printf("port: replay: %u snapshots kept for going back, %.1f MB packed from %.1f MB (%.1f ms each)\n",
               s_packCount, s_packTotal / 1048576.0, s_packRaw / 1048576.0, s_packMs / s_packCount);
    s_packCount = 0;
    s_packRaw = 0;
    s_packMs = 0.0;
    for (i = 0; i < RP_PACK_SLOTS; i++) {
        /* one being packed (4): the thread lets its result go once it sees the slot cleared */
        free(s_pack[i].raw);
        free(s_pack[i].packed);
        memset(&s_pack[i], 0, sizeof(Pack));
    }
    free(s_base);
    s_base = NULL;
    s_baseBytes = 0;
    s_packTotal = 0;
    LeaveCriticalSection(&s_packLock);
}

int __cdecl port_ReplayPack(int slot, void *mem, unsigned int bytes)
{
    if (slot < 0 || slot >= RP_PACK_SLOTS || !pack_Init()) {
        free(mem);
        return 0;
    }
    EnterCriticalSection(&s_packLock);
    if (s_pack[slot].state != 0 || s_packTotal >= RP_PACK_BUDGET) {
        LeaveCriticalSection(&s_packLock);
        free(mem);
        return 0;
    }
    if (slot == 0 && s_base == NULL) {
        s_base = (unsigned char *)mem;  /* kept as it is: the others' base */
        s_baseBytes = bytes;
        s_pack[slot].state = 2;
        LeaveCriticalSection(&s_packLock);
        return 1;
    }
    s_pack[slot].raw = mem;
    s_pack[slot].rawBytes = bytes;
    s_pack[slot].state = 1;
    WakeConditionVariable(&s_packWake);
    LeaveCriticalSection(&s_packLock);
    return 1;
}

int __cdecl port_ReplayPacked(int slot)
{
    int ok;

    if (slot < 0 || slot >= RP_PACK_SLOTS || s_packThread == NULL)
        return 0;
    EnterCriticalSection(&s_packLock);
    ok = s_pack[slot].state == 2;
    LeaveCriticalSection(&s_packLock);
    return ok;
}

/* waits for it to be packed if it is still waiting */
void *__cdecl port_ReplayUnpack(int slot)
{
    void *out = NULL;
    unsigned long long size;

    if (slot < 0 || slot >= RP_PACK_SLOTS || s_packThread == NULL)
        return NULL;
    EnterCriticalSection(&s_packLock);
    while (s_pack[slot].state == 1 || s_pack[slot].state == 4)
        SleepConditionVariableCS(&s_packDone, &s_packLock, INFINITE);
    if (s_pack[slot].state == 2 && slot == 0 && s_base != NULL && s_pack[slot].packed == NULL) {
        out = malloc(s_baseBytes);
        if (out != NULL)
            memcpy(out, s_base, s_baseBytes);
    } else if (s_pack[slot].state == 2) {
        size = ZSTD_getFrameContentSize(s_pack[slot].packed, s_pack[slot].packedBytes);
        if (size != ZSTD_CONTENTSIZE_ERROR && size != ZSTD_CONTENTSIZE_UNKNOWN && size < (64u << 20)) {
            out = malloc((size_t)size);
            if (out != NULL
                && ZSTD_decompress(out, (size_t)size, s_pack[slot].packed, s_pack[slot].packedBytes) != size) {
                free(out);
                out = NULL;
            }
            if (out != NULL && s_pack[slot].xored) {
                if (s_base == NULL) {
                    free(out);
                    out = NULL;
                } else {
                    mem_Xor(out, s_base, (unsigned int)size < s_baseBytes ? (unsigned int)size : s_baseBytes);
                }
            }
        }
    }
    LeaveCriticalSection(&s_packLock);
    return out;
}
