/* gamemem.c - the game's memory (port_gamemem.h): its regions saved, put back and hashed.
 *
 * Both games' rollback keeps its undo log here (Hydro's rollback_port.c, Offroad's rollback_sdl.c), and
 * Offroad's fps setting its saves; Hydro's frame_port.c keeps its own (with the game arena's free middle
 * left out, and the step before's kept for blending). Normal C conventions.
 *
 * Saving or comparing all of it costs milliseconds (Offroad's is 64 MB): the write tracking finds
 * the pages a step or a frame wrote, and only those are copied.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_gamemem.h"

#define MAX_REGIONS 16
#define CHUNK 4096

typedef struct Region {
    unsigned char *base;
    unsigned int size;
    unsigned int off;      /* in a snapshot */
    int watched;           /* MEM_WRITE_WATCH: Windows tracks its writes */
} Region;

struct PortMemSnap {
    unsigned int size;
    unsigned char *data;
};

static Region s_regions[MAX_REGIONS];
static int s_count;
static unsigned int s_total;

int __cdecl port_MemAddSection(const char *name, unsigned int *size)
{
    unsigned char *image = (unsigned char *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(image + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    size_t len = strlen(name);
    int i, found = 0;

    if (len > 8)
        return 0;
    if (size)
        *size = 0;
    /* every section of that name: the linker keeps apart those whose flags differ (a variable given the
       section by attribute in a file without the pragma comes out initialized data, beside the pragma's
       bss), and taking only the first left the rest out of the game's memory */
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!memcmp(sec[i].Name, name, len) && (len == 8 || sec[i].Name[len] == 0)) {
            if (size)
                *size += sec[i].Misc.VirtualSize;
            port_MemAddRange(image + sec[i].VirtualAddress, sec[i].Misc.VirtualSize);
            found = 1;
        }
    }
    return found;
}

void __cdecl port_MemAddRange(void *base, unsigned int size)
{
    if (s_count == MAX_REGIONS || !base || !size) {
        fprintf(stderr, "port: game memory: region %p (%u bytes) not added\n", base, size);
        return;
    }
    s_regions[s_count].base = base;
    s_regions[s_count].size = size;
    s_regions[s_count].off = s_total;
    s_regions[s_count].watched = 0;
    s_count++;
    s_total += size;
}

void __cdecl port_MemAddWatched(void *base, unsigned int size)
{
    port_MemAddRange(base, size);
    if (s_count && s_regions[s_count - 1].base == base)
        s_regions[s_count - 1].watched = 1;
}

/* --- write tracking */

#define PAGE 4096u
#define MAX_PAGES (1u << 16)   /* written pages noted in one Start..Stop (256 MB) */

static unsigned char **s_pages;   /* the written pages */
static volatile LONG s_pageCount;
static volatile int s_tracking;
static PVOID s_handler;

/* port_MemTrackKeep: the sections stay read-only between one Start..Stop and the next, and only the pages
   written since are made read-only again, rather than all of a game's 40 MB each time (1.5 ms a frame of
   Offroad's fps setting). A page written in many in a row stays writable and counts as written every time:
   copying it costs far less than the fault that would find it out. */
#define HOT_STREAK 12          /* written in this many in a row: hot */
#define HOT_RELEARN 1024       /* after this many, found out again */
typedef struct PageUse {
    unsigned int last;         /* the tracking it was last written in */
    unsigned int streak;
} PageUse;
static int s_keep, s_kept;     /* asked for; the sections are read-only now but for the pages in these */
static unsigned char **s_open[2], **s_hot;  /* writable since the last Start (s_openNow's), and hot */
static int s_openNow;
static volatile LONG s_openCount[2];
static LONG s_hotCount;
static PageUse *s_use[MAX_REGIONS];
static unsigned int s_trackNo = 1;

static int region_Of(const unsigned char *p)
{
    int i;

    for (i = 0; i < s_count; i++)
        if (!s_regions[i].watched && p >= s_regions[i].base && p < s_regions[i].base + s_regions[i].size)
            return i;
    return -1;
}

/* a write to a read-only page of a section while tracking: noted, the page made writable again */
static void list_Add(unsigned char **list, volatile LONG *count, unsigned char *page)
{
    LONG i = InterlockedIncrement(count) - 1;  /* any thread's write is noted */

    if (i < (LONG)MAX_PAGES)
        list[i] = page;
    else
        InterlockedDecrement(count);
}

static LONG CALLBACK track_Fault(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    unsigned char *page;
    DWORD old;

    if ((!s_tracking && !s_kept) || r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2
        || r->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    page = (unsigned char *)(r->ExceptionInformation[1] & ~(ULONG_PTR)(PAGE - 1));
    if (region_Of(page) < 0 || !VirtualProtect(page, PAGE, PAGE_READWRITE, &old))
        return EXCEPTION_CONTINUE_SEARCH;
    if (s_tracking)
        list_Add(s_pages, &s_pageCount, page);
    if (s_kept)
        list_Add(s_open[s_openNow], &s_openCount[s_openNow], page);
    return EXCEPTION_CONTINUE_EXECUTION;
}

void __cdecl port_MemTrackNote(void *page)
{
    if (region_Of(page) < 0)
        return;
    if (s_tracking)
        list_Add(s_pages, &s_pageCount, page);
    if (s_kept)
        list_Add(s_open[s_openNow], &s_openCount[s_openNow], page);
}

static void sections_Protect(DWORD how)
{
    DWORD old;
    int i;

    for (i = 0; i < s_count; i++) {
        if (!s_regions[i].watched)
            VirtualProtect(s_regions[i].base, s_regions[i].size, how, &old);
    }
}

void __cdecl port_MemTrackKeep(int on)
{
    s_keep = on;
    if (!on && s_kept) {
        s_kept = 0;
        sections_Protect(PAGE_READWRITE);
    }
}

/* the lists port_MemTrackKeep needs, empty; 0 if there is no memory for them */
static int kept_Room(void)
{
    int i;

    for (i = 0; i < 2; i++) {
        if (!s_open[i] && !(s_open[i] = malloc(MAX_PAGES * sizeof(*s_open[i]))))
            return 0;
        s_openCount[i] = 0;
    }
    if (!s_hot && !(s_hot = malloc(MAX_PAGES * sizeof(*s_hot))))
        return 0;
    s_hotCount = 0;
    for (i = 0; i < s_count; i++) {
        if (!s_regions[i].watched && !s_use[i] && !(s_use[i] = calloc(s_regions[i].size / PAGE + 1, sizeof(*s_use[i]))))
            return 0;
    }
    return 1;
}

/* a Start with the sections kept: the pages written since the last read-only again but for the hot ones,
   which are noted as written */
static void kept_Start(void)
{
    unsigned char **open = s_open[s_openNow], *from = NULL, *to = NULL;
    LONG i, n = s_openCount[s_openNow];
    DWORD old;

    if (n > (LONG)MAX_PAGES)
        n = MAX_PAGES;
    s_openCount[s_openNow ^ 1] = 0;
    s_openNow ^= 1;
    if (s_trackNo % HOT_RELEARN == 0) {
        for (i = 0; i < s_hotCount; i++)
            VirtualProtect(s_hot[i], PAGE, PAGE_READONLY, &old);
        s_hotCount = 0;
    }
    for (i = 0; i < n; i++) {
        int region = region_Of(open[i]);
        PageUse *u = &s_use[region][(open[i] - s_regions[region].base) / PAGE];

        if (u->last == s_trackNo)
            continue;  /* noted twice */
        u->streak = u->last == s_trackNo - 1 ? u->streak + 1 : 1;
        u->last = s_trackNo;
        if (u->streak >= HOT_STREAK && s_hotCount < (LONG)MAX_PAGES) {
            u->streak = 0;
            s_hot[s_hotCount++] = open[i];
            continue;
        }
        if (open[i] != to) {  /* a run of pages in one call */
            if (from)
                VirtualProtect(from, to - from, PAGE_READONLY, &old);
            from = open[i];
        }
        to = open[i] + PAGE;
    }
    if (from)
        VirtualProtect(from, to - from, PAGE_READONLY, &old);
    s_trackNo++;
    memcpy(s_pages, s_hot, s_hotCount * sizeof(*s_pages));
    s_pageCount = s_hotCount;
}

void __cdecl port_MemTouch(void *buf, unsigned int size)
{
    volatile unsigned char *p, *end;

    if ((!s_tracking && !s_kept) || !size)
        return;
    end = (unsigned char *)buf + size;
    for (p = buf; p < end; p = (unsigned char *)(((ULONG_PTR)p & ~(ULONG_PTR)(PAGE - 1)) + PAGE))
        *p = *p;
}

void __cdecl port_MemTrackStart(void)
{
    int i;

    if (!s_pages && !(s_pages = malloc(MAX_PAGES * sizeof(*s_pages))))
        return;
    if (!s_handler)
        s_handler = AddVectoredExceptionHandler(1, track_Fault);
    s_pageCount = 0;
    for (i = 0; i < s_count; i++) {
        if (s_regions[i].watched)
            ResetWriteWatch(s_regions[i].base, s_regions[i].size);
    }
    if (s_kept) {
        kept_Start();
        s_tracking = 1;
        return;
    }
    s_kept = s_keep && kept_Room();
    s_tracking = 1;
    sections_Protect(PAGE_READONLY);
}

void __cdecl port_MemTrackStop(void)
{
    ULONG_PTR n;
    ULONG gran;
    int i;

    if (!s_kept)
        sections_Protect(PAGE_READWRITE);
    s_tracking = 0;
    for (i = 0; i < s_count; i++) {
        if (!s_regions[i].watched || s_pageCount >= (LONG)MAX_PAGES)
            continue;
        n = MAX_PAGES - s_pageCount;
        if (GetWriteWatch(0, s_regions[i].base, s_regions[i].size, (PVOID *)(s_pages + s_pageCount), &n, &gran) == 0)
            s_pageCount += (LONG)n;
    }
}

unsigned int __cdecl port_MemTrackPages(void)
{
    return (unsigned int)s_pageCount;
}

/* a written page's place in a snapshot, and how much of it is the region's */
static int page_At(const unsigned char *page, unsigned int *off, unsigned int *size)
{
    int i;

    for (i = 0; i < s_count; i++) {
        if (page >= s_regions[i].base && page < s_regions[i].base + s_regions[i].size) {
            unsigned int at = (unsigned int)(page - s_regions[i].base);

            *off = s_regions[i].off + at;
            *size = s_regions[i].size - at < PAGE ? s_regions[i].size - at : PAGE;
            return 1;
        }
    }
    return 0;
}

void __cdecl port_MemSaveTracked(PortMemSnap *snap)
{
    unsigned int i, off, size;

    for (i = 0; i < (unsigned int)s_pageCount; i++)
        if (page_At(s_pages[i], &off, &size))
            memcpy(snap->data + off, s_pages[i], size);
}

void __cdecl port_MemRestoreTracked(const PortMemSnap *snap)
{
    unsigned int i, off, size;

    for (i = 0; i < (unsigned int)s_pageCount; i++)
        if (page_At(s_pages[i], &off, &size))
            memcpy(s_pages[i], snap->data + off, size);
}

/* --- the undo log */

struct PortMemUndo {
    unsigned int count, cap;
    unsigned char **page;    /* each page's address */
    unsigned int *off, *size;
    unsigned char *data;     /* cap pages, as they were before the step */
};

PortMemUndo *__cdecl port_MemUndoNew(void)
{
    return calloc(1, sizeof(PortMemUndo));
}

static int undo_Room(PortMemUndo *u, unsigned int n)
{
    unsigned char **page;
    unsigned int *off, *size;
    unsigned char *data;

    if (n <= u->cap)
        return 1;
    n += n / 2 + 64;
    page = realloc(u->page, n * sizeof(*page));
    if (page)
        u->page = page;
    off = realloc(u->off, n * sizeof(*off));
    if (off)
        u->off = off;
    size = realloc(u->size, n * sizeof(*size));
    if (size)
        u->size = size;
    data = realloc(u->data, (size_t)n * PAGE);
    if (data)
        u->data = data;
    if (!page || !off || !size || !data)
        return 0;
    u->cap = n;
    return 1;
}

void __cdecl port_MemUndoTake(PortMemSnap *base, PortMemUndo *undo)
{
    unsigned int i, n = 0, off, size;

    if (!undo_Room(undo, (unsigned int)s_pageCount)) {
        fprintf(stderr, "port: game memory: no room to keep %ld pages\n", (long)s_pageCount);
        undo->count = 0;
        return;
    }
    for (i = 0; i < (unsigned int)s_pageCount; i++) {
        if (!page_At(s_pages[i], &off, &size))
            continue;
        undo->page[n] = s_pages[i];
        undo->off[n] = off;
        undo->size[n] = size;
        memcpy(undo->data + (size_t)n * PAGE, base->data + off, size);
        memcpy(base->data + off, s_pages[i], size);
        n++;
    }
    undo->count = n;
}

void __cdecl port_MemUndoApply(PortMemSnap *base, const PortMemUndo *undo)
{
    unsigned int i;

    for (i = undo->count; i-- > 0;) {  /* the last first: a page noted twice keeps its first (older) copy */
        memcpy(undo->page[i], undo->data + (size_t)i * PAGE, undo->size[i]);
        memcpy(base->data + undo->off[i], undo->data + (size_t)i * PAGE, undo->size[i]);
    }
}

unsigned int __cdecl port_MemUndoPages(const PortMemUndo *undo)
{
    return undo->count;
}

unsigned int __cdecl port_MemSize(void)
{
    return s_total;
}

PortMemSnap *__cdecl port_MemSnapNew(void)
{
    PortMemSnap *s = calloc(1, sizeof(*s));

    if (!s)
        return NULL;
    s->size = s_total;
    s->data = malloc(s_total ? s_total : 1);
    if (!s->data) {
        free(s);
        return NULL;
    }
    return s;
}

void __cdecl port_MemSave(PortMemSnap *snap)
{
    unsigned char *p = snap->data;
    int i;

    for (i = 0; i < s_count; i++) {
        memcpy(p, s_regions[i].base, s_regions[i].size);
        p += s_regions[i].size;
    }
}

/* whole words compared, without stopping early, so the compiler makes it vector code */
static int chunk_Differs(const unsigned char *a, const unsigned char *b, unsigned int size)
{
    const unsigned int *x = (const unsigned int *)a, *y = (const unsigned int *)b;
    unsigned int acc = 0, i;

    for (i = 0; i < size / 4; i++)
        acc |= x[i] ^ y[i];
    for (i = size & ~3u; i < size; i++)
        acc |= a[i] ^ b[i];
    return acc != 0;
}

void __cdecl port_MemRestore(const PortMemSnap *snap)
{
    const unsigned char *p = snap->data;
    unsigned int at, n;
    int i;

    for (i = 0; i < s_count; i++) {
        for (at = 0; at < s_regions[i].size; at += n) {
            n = s_regions[i].size - at < CHUNK ? s_regions[i].size - at : CHUNK;
            if (chunk_Differs(s_regions[i].base + at, p + at, n))
                memcpy(s_regions[i].base + at, p + at, n);
        }
        p += s_regions[i].size;
    }
}

unsigned long long __cdecl port_MemHash(void)
{
    unsigned long long h = 0xcbf29ce484222325ull;
    unsigned int j;
    int i;

    for (i = 0; i < s_count; i++) {
        const unsigned int *w = (const unsigned int *)s_regions[i].base;

        for (j = 0; j < s_regions[i].size / 4; j++)
            h = (h ^ w[j]) * 0x100000001b3ull;
    }
    return h;
}

/* the words that differ from the snapshot, each given to each (its address, now, in the snapshot),
   the first max of them; how many differ in all */
unsigned int __cdecl port_MemDiff(const PortMemSnap *snap, void(__cdecl *each)(void *addr, unsigned int now, unsigned int was),
                                  unsigned int max)
{
    const unsigned char *p = snap->data;
    unsigned int at, n, k, count = 0;
    int i;

    for (i = 0; i < s_count; i++) {
        for (at = 0; at < s_regions[i].size; at += n) {
            n = s_regions[i].size - at < CHUNK ? s_regions[i].size - at : CHUNK;
            if (!chunk_Differs(s_regions[i].base + at, p + at, n))
                continue;
            for (k = 0; k + 4 <= n; k += 4) {
                unsigned int now, was;

                memcpy(&now, s_regions[i].base + at + k, 4);
                memcpy(&was, p + at + k, 4);
                if (now != was && count++ < max && each)
                    each(s_regions[i].base + at + k, now, was);
            }
        }
        p += s_regions[i].size;
    }
    return count;
}
