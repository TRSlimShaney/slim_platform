/* rewind.c - going back steps (port_rewind.h): a ring of the last steps' undo logs (gamemem.c), over one
 * base copy of the memory as the next step starts.
 *
 * A step costs what it writes, not the whole memory: its pages are noted as it runs, kept as the base has
 * them, and the base brought up to now. Going back copies the steps' pages back, newest first.
 */
#include <windows.h>
#include <string.h>

#include "port_gamemem.h"
#include "port_rewind.h"

static PortMemSnap *s_base;                     /* the memory as the next step starts */
static PortMemUndo *s_undo[PORT_REWIND_MAX];    /* each step's pages as they were before it */
static unsigned int s_step[PORT_REWIND_MAX];    /* the step each holds, */
static int s_kept[PORT_REWIND_MAX];             /*   if it holds one */
static unsigned int s_ring;
static int s_open;                              /* a step's writes are being tracked */
static LONGLONG s_backAt;                       /* when the last rollback started */
static PortRewindStats s_stats;

static LONGLONG counter(void)
{
    LARGE_INTEGER now;

    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

static double ms_Since(LONGLONG t0)
{
    static LARGE_INTEGER freq;

    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    return (double)(counter() - t0) * 1000.0 / (double)freq.QuadPart;
}

int __cdecl port_RewindInit(int steps)
{
    static int tried;
    int i;

    if (tried)
        return s_base != NULL;
    tried = 1;
    s_ring = steps < 2 ? 2 : steps > PORT_REWIND_MAX ? PORT_REWIND_MAX : steps;
    for (i = 0; i < (int)s_ring; i++) {
        if (!(s_undo[i] = port_MemUndoNew()))
            return 0;
    }
    return (s_base = port_MemSnapNew()) != NULL;
}

void __cdecl port_RewindReset(void)
{
    memset(s_kept, 0, sizeof(s_kept));
    port_RewindRebase();
}

void __cdecl port_RewindRebase(void)
{
    port_MemSave(s_base);
}

void __cdecl port_RewindBegin(void)
{
    port_MemTrackStart();
    s_open = 1;
}

void __cdecl port_RewindKeep(unsigned int step)
{
    LONGLONG t0 = counter();
    unsigned int i, pages;

    if (!s_open)
        return;
    port_MemTrackStop();
    s_open = 0;
    i = step % s_ring;
    port_MemUndoTake(s_base, s_undo[i]);
    s_step[i] = step;
    s_kept[i] = 1;
    pages = port_MemUndoPages(s_undo[i]);
    s_stats.pages += pages;
    if (pages > s_stats.pagesMost)
        s_stats.pagesMost = pages;
    s_stats.keepMs += ms_Since(t0);
    s_stats.keeps++;
}

void __cdecl port_RewindSkip(void)
{
    if (!s_open)
        return;
    port_MemTrackStop();
    s_open = 0;
    port_MemSaveTracked(s_base);
}

int __cdecl port_RewindBack(unsigned int from, unsigned int to)
{
    LONGLONG t0 = counter();
    unsigned int f;

    if (to - from >= s_ring)
        return 0;
    for (f = from; f != to; f++) {
        if (!s_kept[f % s_ring] || s_step[f % s_ring] != f)
            return 0;
    }
    for (f = to; f != from;) {
        f--;
        port_MemUndoApply(s_base, s_undo[f % s_ring]);
    }
    s_backAt = t0;
    s_stats.backMs += ms_Since(t0);
    s_stats.backs++;
    return 1;
}

void __cdecl port_RewindDone(unsigned int steps)
{
    double ms = ms_Since(s_backAt);

    s_stats.rewinds++;
    s_stats.again += steps;
    if (steps > s_stats.againMost)
        s_stats.againMost = steps;
    s_stats.by[steps < PORT_REWIND_MAX ? steps : PORT_REWIND_MAX - 1]++;
    s_stats.ms += ms;
    if (ms > s_stats.msMost) {
        s_stats.msMost = ms;
        s_stats.msMostSteps = steps;
    }
}

const PortRewindStats *__cdecl port_RewindStats(void)
{
    return &s_stats;
}

void __cdecl port_RewindStatsReset(void)
{
    memset(&s_stats, 0, sizeof(s_stats));
}
