/* pace.c - when the next frame between steps is due (port_pace.h). */
#include <windows.h>

#include "port_pace.h"

int __cdecl port_DisplayHz(void);  /* vblank_sdl.c */

static long long freq(void)
{
    static LARGE_INTEGER f;

    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

long long __cdecl port_PaceNow(void)
{
    LARGE_INTEGER now;

    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

double __cdecl port_PaceMs(long long ticks)
{
    return (double)ticks * 1000.0 / (double)freq();
}

void __cdecl port_PaceWait(long long until)
{
    for (;;) {
        long long left = until - port_PaceNow();

        if (left <= 0)
            return;
        if (left * 1000 / freq() >= 2)
            Sleep(1);
        else
            YieldProcessor();
    }
}

long long __cdecl port_PaceTake(PortPace *p, long long now, double rate)
{
    long long due = p->next > now - freq() / 10 ? p->next : now;

    p->next = due + (long long)((double)freq() / rate);
    return due;
}

double __cdecl port_PaceUnheld(PortPace *p, int shown, long long now, int *hz)
{
    double rate;

    if (!shown) {
        p->count = 0;
        return 0.0;
    }
    if (p->count++ == 0) {
        p->from = now;
        return 0.0;
    }
    if (now - p->from < freq())
        return 0.0;
    rate = (double)(p->count - 1) * (double)freq() / (double)(now - p->from);
    p->count = 0;
    *hz = port_DisplayHz();
    return *hz > 0 && rate > *hz * 1.1 ? rate : 0.0;
}
