/* texcache.c - the port's own: the upscaled textures kept on disk (the tex-cache setting), so a
 * texture FSR has upscaled once (platform/fsr.c, tex-upscale) is read back the next time it's
 * needed instead of upscaled again. FSR 4X costs tens of milliseconds a texture, which a track's
 * load multiplies by hundreds.
 *
 * Each upscale is named by a 128-bit key (port_TexCacheKey): a hash of the texels it starts from
 * and of everything else its result depends on (fsr.c's version of the algorithm, the
 * texture's format and size, the scale, the sharpening, the dedither). A file, KEY.htc, holds one
 * result:
 *     "HTTC", the format's version, the key, the width and height, the size of the pixels and of
 *     their compressed form; then the pixels, 0xAARRGGBB, each byte less the same byte of the
 *     pixel to its left (smaller when compressed), as one zstd frame at level 1 with zstd's
 *     content checksum (cmake/deps.cmake fetches zstd 1.5.7 whole: libchdr bundles only its
 *     decoder).
 * A file that doesn't read back exactly (another key, another size, a bad checksum) counts as
 * missing, and is written again. Format 1 (2026-12-06, the first day: KEY.ftc, deflated with
 * miniz) decoded at a third of zstd's speed (1.45 ms a texture at FSR 4X against 0.44); its files
 * are deleted once at start-up, on a thread of their own (tc_sweep).
 *
 * Reading is done where the texture is uploaded, on the game's thread (port_TexCacheLoad).
 * Writing isn't: the result is copied and queued (port_TexCacheSave), and a thread of its own
 * compresses and writes it, to a temporary file renamed into place, so a file is either whole or
 * not there. If the queue is full the copy isn't kept (it's upscaled again next time); at exit
 * the queue is written out for up to TC_EXIT_MS. The files go in texcache\ in the game folder;
 * nothing is ever removed (deleting the folder empties the cache).
 *
 * Compiled with the normal C conventions (platform/), as zstd is; fsr.c calls in through
 * __cdecl.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include <zstd.h>

#include "port_texcache.h"

#define TC_MAGIC 0x43545448u  /* "HTTC" */
#define TC_FORMAT 2
#define TC_LEVEL 1
#define TC_QUEUE 64           /* results waiting to be written */
#define TC_EXIT_MS 10000      /* at exit, the most the queue's writing may take */

typedef struct TcHeader {
    uint32_t magic;
    uint32_t format;
    uint64_t a, b;
    uint32_t w, h;
    uint32_t rawBytes;
    uint32_t packedBytes;
} TcHeader;

typedef struct TcJob {
    TexKey key;
    int w, h;
    unsigned int *argb;
} TcJob;

int g_portTexCache = 1;  /* tex-cache: 1 on (the default), 0 off */

static char s_dir[MAX_PATH];
static int s_ready;  /* the folder is there (made at the first save) */
static CRITICAL_SECTION s_lock;
static CONDITION_VARIABLE s_wake, s_idle;
static TcJob s_queue[TC_QUEUE];
static int s_head, s_count, s_busy;
static HANDLE s_thread;
static int s_writeFailed;
/* for the log at exit */
static int s_hits, s_misses, s_written, s_dropped;
static double s_hitMs, s_missMs;

static double tc_ms(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;

    if (f.QuadPart == 0)
        QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static uint64_t tc_mix(uint64_t h)
{
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return h;
}

static void tc_add(TexKey *k, uint64_t v)
{
    k->a = (k->a ^ v) * 0x9E3779B97F4A7C15ull;
    k->a ^= k->a >> 29;
    k->b += v * 0xC2B2AE3D27D4EB4Full;
    k->b = (k->b << 31 | k->b >> 33) * 0x165667B19E3779F9ull;
}

/* The key of an upscale: params (n words: what the result depends on besides its texels), then
   rows rows of rowBytes bytes, pitch bytes apart, at data. */
void __cdecl port_TexCacheKey(TexKey *key, const void *data, int rowBytes, int rows, int pitch,
                              const unsigned int *params, int n)
{
    const unsigned char *row = (const unsigned char *)data;
    uint64_t v;
    int i, y;

    key->a = 0x484954484F4E5452ull;
    key->b = 0x2D54455843414348ull;
    for (i = 0; i < n; i++)
        tc_add(key, params[i]);
    tc_add(key, (uint64_t)rowBytes << 32 | (uint32_t)rows);
    for (y = 0; y < rows; y++, row += pitch) {
        for (i = 0; i + 8 <= rowBytes; i += 8) {
            memcpy(&v, row + i, 8);
            tc_add(key, v);
        }
        if (i < rowBytes) {
            v = 0;
            memcpy(&v, row + i, (size_t)(rowBytes - i));
            tc_add(key, v);
        }
    }
    key->a = tc_mix(key->a);
    key->b = tc_mix(key->b ^ key->a);
}

static void tc_path(char *path, size_t size, const TexKey *key, const char *suffix)
{
    snprintf(path, size, "%s\\%016llx%016llx%s", s_dir, key->a, key->b, suffix);
}

/* each byte less the same byte of the pixel to its left (filter 1), or back (filter 0) */
static void tc_filter(unsigned char *p, int w, int h, int forward)
{
    int x, y, row = w * 4;

    for (y = 0; y < h; y++, p += row) {
        if (forward) {
            for (x = row - 1; x >= 4; x--)
                p[x] = (unsigned char)(p[x] - p[x - 4]);
        } else {
            for (x = 4; x < row; x++)
                p[x] = (unsigned char)(p[x] + p[x - 4]);
        }
    }
}

/* The cached result for key, w x h, into out (room for w * h pixels): 1 if there is one. */
int __cdecl port_TexCacheLoad(const TexKey *key, unsigned int *out, int w, int h)
{
    char path[MAX_PATH + 48];
    TcHeader hd;
    HANDLE f;
    DWORD got;
    unsigned char *packed;
    static ZSTD_DCtx *dctx;
    size_t raw = (size_t)w * h * 4;
    double t0 = tc_ms();
    int ok = 0;

    if (!s_dir[0])
        return 0;
    if (dctx == NULL && (dctx = ZSTD_createDCtx()) == NULL)
        return 0;
    tc_path(path, sizeof(path), key, ".htc");
    f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    if (ReadFile(f, &hd, sizeof(hd), &got, NULL) && got == sizeof(hd) && hd.magic == TC_MAGIC
        && hd.format == TC_FORMAT && hd.a == key->a && hd.b == key->b && hd.w == (uint32_t)w
        && hd.h == (uint32_t)h && hd.rawBytes == raw && hd.packedBytes > 0
        && hd.packedBytes <= ZSTD_compressBound(raw)) {
        packed = (unsigned char *)malloc(hd.packedBytes);
        if (packed != NULL && ReadFile(f, packed, hd.packedBytes, &got, NULL) && got == hd.packedBytes) {
            /* the checksum is checked as the frame is decoded: an error if it differs */
            if (ZSTD_getFrameContentSize(packed, hd.packedBytes) == raw
                && ZSTD_decompressDCtx(dctx, out, raw, packed, hd.packedBytes) == raw) {
                tc_filter((unsigned char *)out, w, h, 0);
                ok = 1;
            }
        }
        free(packed);
    }
    CloseHandle(f);
    if (ok) {
        s_hits++;
        s_hitMs += tc_ms() - t0;
    }
    return ok;
}

/* one result written: filtered, compressed, to a temporary file renamed into place (cctx: the
   writer's own) */
static void tc_write(ZSTD_CCtx *cctx, TcJob *j)
{
    char path[MAX_PATH + 48], tmp[MAX_PATH + 48];
    TcHeader hd;
    size_t raw = (size_t)j->w * j->h * 4;
    size_t n = ZSTD_compressBound(raw);
    unsigned char *packed = (unsigned char *)malloc(n);
    HANDLE f;
    DWORD put;
    int ok = 0;

    if (packed == NULL)
        return;
    memset(&hd, 0, sizeof(hd));
    hd.magic = TC_MAGIC;
    hd.format = TC_FORMAT;
    hd.a = j->key.a;
    hd.b = j->key.b;
    hd.w = (uint32_t)j->w;
    hd.h = (uint32_t)j->h;
    hd.rawBytes = (uint32_t)raw;
    tc_filter((unsigned char *)j->argb, j->w, j->h, 1);
    n = ZSTD_compress2(cctx, packed, n, j->argb, raw);
    if (!ZSTD_isError(n)) {
        hd.packedBytes = (uint32_t)n;
        tc_path(tmp, sizeof(tmp), &j->key, "");
        snprintf(tmp + strlen(tmp), sizeof(tmp) - strlen(tmp), ".%lu.tmp", GetCurrentProcessId());
        f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            ok = WriteFile(f, &hd, sizeof(hd), &put, NULL) && put == sizeof(hd)
                 && WriteFile(f, packed, (DWORD)n, &put, NULL) && put == n;
            CloseHandle(f);
            tc_path(path, sizeof(path), &j->key, ".htc");
            if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileA(tmp);
                ok = 0;
            }
        }
    }
    free(packed);
    if (ok) {
        s_written++;
    } else if (!s_writeFailed) {
        s_writeFailed = 1;
        printf("port: tex cache: can't write in %s (error %lu)\n", s_dir, GetLastError());
    }
}

static DWORD WINAPI tc_writer(LPVOID arg)
{
    TcJob j;
    ZSTD_CCtx *cctx = ZSTD_createCCtx();

    (void)arg;
    if (cctx != NULL) {
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, TC_LEVEL);
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_checksumFlag, 1);
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_contentSizeFlag, 1);
    }
    EnterCriticalSection(&s_lock);
    for (;;) {
        while (s_count == 0)
            SleepConditionVariableCS(&s_wake, &s_lock, INFINITE);
        j = s_queue[s_head];
        s_head = (s_head + 1) % TC_QUEUE;
        s_count--;
        s_busy = 1;
        LeaveCriticalSection(&s_lock);
        if (cctx != NULL)
            tc_write(cctx, &j);
        free(j.argb);
        EnterCriticalSection(&s_lock);
        s_busy = 0;
        if (s_count == 0)
            WakeAllConditionVariable(&s_idle);
    }
    return 0;
}

/* Keep an upscale's result, w x h at argb, under key: copied and queued for the writer. ms: what
   the upscale took (for the log). */
void __cdecl port_TexCacheSave(const TexKey *key, const unsigned int *argb, int w, int h, double ms)
{
    TcJob *j;
    unsigned int *copy;

    s_misses++;
    s_missMs += ms;
    if (!s_dir[0] || s_writeFailed)
        return;
    if (!s_ready) {
        CreateDirectoryA(s_dir, NULL);
        s_ready = 1;
    }
    if (s_thread == NULL) {
        s_thread = CreateThread(NULL, 0, tc_writer, NULL, 0, NULL);
        if (s_thread == NULL) {
            s_writeFailed = 1;
            return;
        }
        SetThreadPriority(s_thread, THREAD_PRIORITY_BELOW_NORMAL);
    }
    copy = (unsigned int *)malloc((size_t)w * h * 4);
    if (copy == NULL)
        return;
    memcpy(copy, argb, (size_t)w * h * 4);
    EnterCriticalSection(&s_lock);
    if (s_count == TC_QUEUE) {
        LeaveCriticalSection(&s_lock);
        free(copy);
        s_dropped++;
        return;
    }
    j = &s_queue[(s_head + s_count) % TC_QUEUE];
    j->key = *key;
    j->w = w;
    j->h = h;
    j->argb = copy;
    s_count++;
    WakeConditionVariable(&s_wake);
    LeaveCriticalSection(&s_lock);
}

/* at exit: what's queued written (for up to TC_EXIT_MS), and what the cache did */
static void tc_exit(void)
{
    DWORD start = GetTickCount();

    if (s_thread != NULL) {
        EnterCriticalSection(&s_lock);
        while ((s_count > 0 || s_busy) && GetTickCount() - start < TC_EXIT_MS)
            SleepConditionVariableCS(&s_idle, &s_lock, 100);
        LeaveCriticalSection(&s_lock);
    }
    if (s_hits || s_misses)
        printf("port: tex cache: %d read (%.0f ms), %d upscaled (%.0f ms), %d written, %d not kept\n", s_hits,
               s_hitMs, s_misses, s_missMs, s_written, s_dropped + s_count);
}

/* format 1's files (KEY.ftc), deleted: none is ever read again */
static DWORD WINAPI tc_sweep(LPVOID arg)
{
    char pattern[MAX_PATH + 16], path[MAX_PATH + 300];
    WIN32_FIND_DATAA fd;
    HANDLE find;
    int n = 0;

    (void)arg;
    snprintf(pattern, sizeof(pattern), "%s\\*.ftc", s_dir);
    find = FindFirstFileA(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    do {
        snprintf(path, sizeof(path), "%s\\%s", s_dir, fd.cFileName);
        n += DeleteFileA(path) != 0;
    } while (FindNextFileA(find, &fd));
    FindClose(find);
    printf("port: tex cache: %d files of the old format deleted\n", n);
    return 0;
}

/* win_sdl.c, at start-up: the cache's folder, texcache\ in the game folder */
void __cdecl port_TexCacheInit(const char *gameDir)
{
    char pattern[MAX_PATH + 16];
    WIN32_FIND_DATAA fd;
    HANDLE find, sweep;

    snprintf(s_dir, sizeof(s_dir), "%s\\texcache", gameDir);
    InitializeCriticalSection(&s_lock);
    InitializeConditionVariable(&s_wake);
    InitializeConditionVariable(&s_idle);
    atexit(tc_exit);
    snprintf(pattern, sizeof(pattern), "%s\\*.ftc", s_dir);
    find = FindFirstFileA(pattern, &fd);
    if (find != INVALID_HANDLE_VALUE) {
        FindClose(find);
        sweep = CreateThread(NULL, 0, tc_sweep, NULL, 0, NULL);
        if (sweep != NULL) {
            SetThreadPriority(sweep, THREAD_PRIORITY_LOWEST);
            CloseHandle(sweep);
        }
    }
}
