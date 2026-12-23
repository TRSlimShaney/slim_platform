/* port_gamemem.h - the game's memory (platform/gamemem.c): the regions that hold a game's state
 * (its globals, in sections of their own, and its heaps), saved and put back whole, and hashed.
 *
 * What frames drawn between steps need (docs/plan.md, Timing): a frame that only draws runs, and
 * the memory goes back to what the step left. A game names its regions once at start-up.
 *
 * Called from a game's host or glue, so every function carries its convention.
 */
#ifndef PORT_GAMEMEM_H
#define PORT_GAMEMEM_H

/* The exe's sections of that name (".gdata"): 1 if it has one, their sizes summed in *size if size isn't NULL */
int __cdecl port_MemAddSection(const char *name, unsigned int *size);
/* a block of the game's (a heap) */
void __cdecl port_MemAddRange(void *base, unsigned int size);
/* the bytes the regions hold */
unsigned int __cdecl port_MemSize(void);

typedef struct PortMemSnap PortMemSnap;

/* a snapshot's room, for the regions named so far; NULL if there's no memory for it */
PortMemSnap *__cdecl port_MemSnapNew(void);
void __cdecl port_MemSave(PortMemSnap *snap);
/* back to the snapshot: only the 4 KB pieces that differ are written */
void __cdecl port_MemRestore(const PortMemSnap *snap);
/* a hash of the memory as it is */
unsigned long long __cdecl port_MemHash(void);
/* the words that differ from the snapshot, the first max given to each (its address, the word now
   and in the snapshot): how many differ in all (the rollback test) */
unsigned int __cdecl port_MemDiff(const PortMemSnap *snap,
                                  void(__cdecl *each)(void *addr, unsigned int now, unsigned int was), unsigned int max);

/* Write tracking: which 4 KB pages are written between Start and Stop. A heap added with
   port_MemAddWatched (allocated with MEM_WRITE_WATCH) is read from Windows' write watch; the rest
   (the sections) are made read-only meanwhile, and the first write to a page is caught, noted and
   let through (from any thread). Only for code that writes the game's memory from user mode: a
   system call that writes into a read-only page fails instead. */
void __cdecl port_MemAddWatched(void *base, unsigned int size);  /* port_MemAddRange's, watched */
void __cdecl port_MemTrackStart(void);
void __cdecl port_MemTrackStop(void);
unsigned int __cdecl port_MemTrackPages(void);
/* 1: from the next Start on the sections stay read-only between a Stop and the next Start too, which makes
   both cheap (Offroad's fps setting: one of each a frame); 0: writable again, for code that writes them some
   other way (a load, a menu). Not between a Start and its Stop. */
void __cdecl port_MemTrackKeep(int on);
/* a page of a section written while tracking, which a fault handler of the caller's let through (it would
   have been caught otherwise) */
void __cdecl port_MemTrackNote(void *page);
/* before a system call writes into buf (a file read): while tracking (or kept), its pages written first from user mode
   (each one's first byte, the same), so they are noted and writable (the call would fail on a read-only one) */
void __cdecl port_MemTouch(void *buf, unsigned int size);  /* the pages written in the last Start..Stop */
/* the pages written in the last Start..Stop copied into the snapshot, or back from it */
void __cdecl port_MemSaveTracked(PortMemSnap *snap);
void __cdecl port_MemRestoreTracked(const PortMemSnap *snap);

/* Snapshots followed: kept so that saving into one, or putting it back, copies only the pages written since it and
   the memory were last the same. For more than one, each saved and put back at its own times (Hydro's fps setting:
   the memory as a step's draw starts, after the step, and the step before's), and a Start..Stop above may be open
   meanwhile (its rollback's). port_MemFollow: from now on this one is (up to 4; 0 if it can't be), after every region
   is named. port_MemFollowOn: 0 nothing is tracked (a save copies everything, a restore what differs), 1 the watched
   heaps are, 2 the sections too (read-only, as port_MemTrackKeep's: not over code that has the system write into
   them, but for port_MemTouch). */
int __cdecl port_MemFollow(PortMemSnap *snap);
void __cdecl port_MemFollowOn(int how);
void __cdecl port_MemFollowSave(PortMemSnap *snap);
void __cdecl port_MemFollowRestore(PortMemSnap *snap);
/* where size bytes of the memory at p are in a snapshot; NULL if they aren't in one region */
const void *__cdecl port_MemSnapAt(const PortMemSnap *snap, const void *p, unsigned int size);

/* An undo log, for going back steps (rollback): a base snapshot kept as the memory is when a step
   starts, and for each step the pages it wrote as they were before it. Each step runs tracked
   (Start..Stop above); after it, port_MemUndoTake keeps the pages it wrote as base has them, then
   brings base up to now. port_MemUndoApply undoes one step: its pages back, in the memory and in
   base. Steps are undone newest first. */
typedef struct PortMemUndo PortMemUndo;

PortMemUndo *__cdecl port_MemUndoNew(void);
void __cdecl port_MemUndoTake(PortMemSnap *base, PortMemUndo *undo);
void __cdecl port_MemUndoApply(PortMemSnap *base, const PortMemUndo *undo);
unsigned int __cdecl port_MemUndoPages(const PortMemUndo *undo);

#endif
