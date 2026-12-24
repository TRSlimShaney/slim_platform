/* port_pace.h - when the next frame between steps is due (platform/pace.c), for a game's fps setting.
 *
 * Times are the performance counter's ticks. A game's step keeps its own clock (Hydro's 30 Hz one, Offroad's
 * frame gate): this only spaces the frames shown between steps.
 *
 * Called from a game's host or glue, so every function carries its convention.
 */
#ifndef PORT_PACE_H
#define PORT_PACE_H

typedef struct PortPace {
    long long next;          /* when the next frame is due; set it to put the frames in step with something */
    long long from;          /* port_PaceUnheld's: the frames counted since */
    unsigned int count;
} PortPace;

long long __cdecl port_PaceNow(void);
double __cdecl port_PaceMs(long long ticks);
/* until then: asleep while it is 2 ms off or more, then spinning */
void __cdecl port_PaceWait(long long until);

/* the frame due by now is taken, the next due 1 / rate s after it: when it was due (now, if that is over
   100 ms ago: the frames missed aren't made up) */
long long __cdecl port_PaceTake(PortPace *p, long long now, double rate);

/* Vsync that the driver ignores (Radeon Enhanced Sync, Fast Sync, vsync forced off; vblank_sdl.c): asked at
   each frame, now being when it started and shown 0 if it wasn't one between steps (the count starts again:
   menus and loads). Once a second of them came over a tenth faster than the display's rate (port_DisplayHz,
   given back in *hz), their rate; else 0 */
double __cdecl port_PaceUnheld(PortPace *p, int shown, long long now, int *hz);

#endif
