/* port_rewind.h - going back steps (platform/rewind.c), for a game's rollback: the last steps' writes kept, the
 * game's memory put back to where one of them started, and how often and how long that took.
 *
 * A step is a number that goes up by one a step (Hydro's a race frame, Offroad's a race step). The game's
 * memory is what it named to port_gamemem.h, whose undo log this keeps a ring of. What stays a game's own:
 * when to go back and how far, running the steps again (silent, not shown, with the controls they had), and
 * whatever of a step's isn't in that memory (its controls, its sounds).
 *
 *   steps in a row start    port_RewindReset
 *   each step, first or     port_RewindBegin, the step, port_RewindKeep(step)
 *     again
 *   a rollback              port_RewindBack(from, to); from .. to - 1 again, each as above; port_RewindDone
 *
 * Called from a game's host or glue, so every function carries its convention.
 */
#ifndef PORT_REWIND_H
#define PORT_REWIND_H

#define PORT_REWIND_MAX 32   /* steps kept at most */

/* once, after every region of the memory is named: room for the last steps' writes (steps, up to
   PORT_REWIND_MAX: a rollback goes back one less at most). 0 if there's no memory for it; asked again, the
   same answer */
int __cdecl port_RewindInit(int steps);
/* steps in a row start: none kept, the memory as it is where the next one starts */
void __cdecl port_RewindReset(void);
/* the memory put back by other means (a snapshot): it is where the next step starts */
void __cdecl port_RewindRebase(void);

/* a step about to run: its writes tracked (port_MemTrackStart) */
void __cdecl port_RewindBegin(void);
/* it has run: what it wrote kept. Nothing without a Begin before it */
void __cdecl port_RewindKeep(unsigned int step);
/* it didn't step after all: what was written belongs to the step before it */
void __cdecl port_RewindSkip(void);

/* the memory as step from started, to being the next that hasn't run: 0, and nothing done, if a step between
   them isn't kept */
int __cdecl port_RewindBack(unsigned int from, unsigned int to);
/* a rollback's steps have run again, that many: counted, and timed since its port_RewindBack */
void __cdecl port_RewindDone(unsigned int steps);

typedef struct PortRewindStats {
    unsigned int keeps;             /* steps kept, first or again; the ms that took; their 4 KB pages */
    double keepMs;
    unsigned long long pages;
    unsigned int pagesMost;         /* the most in one step */
    unsigned int backs;             /* times the memory was put back, and the ms that took */
    double backMs;
    unsigned int rewinds;           /* rollbacks done; the steps run again, and the most in one */
    unsigned int again, againMost;
    double ms, msMost;              /* theirs, the steps run again included; the longest */
    unsigned int msMostSteps;       /* how many steps that one ran */
    unsigned int by[PORT_REWIND_MAX];  /* rollbacks by steps run again */
} PortRewindStats;

const PortRewindStats *__cdecl port_RewindStats(void);
void __cdecl port_RewindStatsReset(void);

#endif
