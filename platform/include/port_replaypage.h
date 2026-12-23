/* port_replaypage.h - the REPLAYS page of the platform's menu (platform/menu_replays.c), for every game
 * that records its races into platform/replay_file.c's replays\ folder.
 *
 * The page lists the races recorded, newest first, or one track's (SHOW), its finishes fastest first; with
 * the replays setting (how many recent races are kept) at its top. Enter on a race plays it (now, or as the
 * game next can), Left or Right keeps it for good or lets it go.
 *
 * A game gives the page its table entry (build, enter: port_ReplayPage*) and what it needs to know of the
 * game (PortReplayGame, port_ReplayPageSet). Every function is __cdecl, whatever the game's default.
 */
#ifndef PORT_REPLAYPAGE_H
#define PORT_REPLAYPAGE_H

struct PortMenuItem;

typedef struct PortReplayGame {
    int keepSetting;                          /* the replays setting's number (REPLAYS KEPT) */
    int(__cdecl *start)(const char *path);    /* the replay played (or armed to play); 0 if it can't */
    int(__cdecl *playsNow)(void);             /* Enter plays a race at once here */
    const char *later;                        /* else when it plays, for the rows' hint ("PLAYS AT THE TITLE") */
} PortReplayGame;

void __cdecl port_ReplayPageSet(const PortReplayGame *game);

/* the page's entry in the game's table (port_menu.h's PortMenuPage) */
int __cdecl port_ReplayPageBuild(struct PortMenuItem *items, int max);
void __cdecl port_ReplayPageEnter(void);

#endif
