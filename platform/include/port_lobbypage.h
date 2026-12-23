/* port_lobbypage.h - the LOBBY page of the platform's menu (platform/menu_lobby.c), for every game
 * with internet lobbies (platform/net_lobby.c).
 *
 * The page is built each pass from what the lobby and the link know: the lobby's name and address,
 * its members with their round trips (the owner can remove one), the input delay, rollback and the route,
 * the direct connections answer; then START RACE (the owner, with someone to race), and where the
 * link can be opened and closed HOST A GAME, JOIN, PASSWORD, LEAVE, and the lobby server's games.
 * A guest of a lobby that allows direct connections is first asked whether the others may see its
 * address, in place of the page; the page opens by itself for that, and the first time the game is
 * where it opens it in a lobby.
 *
 * A game gives the page its table entry (build, title, enter, back: port_LobbyPage*), what it needs
 * to know of the game (PortLobbyGame, port_LobbyPageSet), and calls port_LobbyPagePass between
 * frames, and port_LobbyPageOut when the lobby server put this machine out of its lobby.
 * Every function is __cdecl, whatever the game's default.
 */
#ifndef PORT_LOBBYPAGE_H
#define PORT_LOBBYPAGE_H

struct PortMenuItem;

typedef struct PortLobbyGame {
    int page;                                   /* the LOBBY page's number in the game's table */
    int(__cdecl *up)(void);                     /* the game's states are up: the page works between frames */
    int(__cdecl *atRest)(void);                 /* the link can be opened and closed now (the attract mode) */
    int(__cdecl *opensHere)(void);              /* the page may open by itself now */
    int(__cdecl *playing)(void);                /* a game is under way (not the front end) */
    int(__cdecl *relink)(int up);               /* the link opened (1) or closed (0) now; 1 if done */
    int(__cdecl *delayPreview)(int *worstMs);   /* the input delay a race would have now */
    int(__cdecl *netActive)(void);              /* the link is on (a lobby's or LAN play's) */
    const char *(__cdecl *connectTo)(void);     /* CONNECT TO HOST's address, "" if none */
    const char *(__cdecl *lobbyServer)(void);   /* LOBBY SERVER's, "" if none */
    void(__cdecl *lanLeft)(void);               /* LEAVE LAN PLAY done: the game's LAN setting off (may be NULL) */
    /* NULL: the owner's START RACE starts every member's race (port_LobbyTakeStart); else the game's
       own way to start one, said in its place (Offroad: any player's choice of a game takes in the
       others) */
    const char *howToStart;
    int(__cdecl *rollback)(void);               /* the frames of rollback a race would have now, 0 off (may be NULL) */
} PortLobbyGame;

void __cdecl port_LobbyPageSet(const PortLobbyGame *game);

/* the page's entry in the game's table (port_menu.h's PortMenuPage) */
int __cdecl port_LobbyPageBuild(struct PortMenuItem *items, int max);
const char *__cdecl port_LobbyPageTitle(void);
void __cdecl port_LobbyPageEnter(void);
int __cdecl port_LobbyPageBack(void);

/* between frames: HOST, JOIN and LEAVE done a pass after the page shows them under way; the page
   opening by itself */
void __cdecl port_LobbyPagePass(void);
/* the server said this machine is out of its lobby (why, for the page): off the link, alone; 1 once
   done (only where the link can be closed, and not while the page is doing something of its own) */
int __cdecl port_LobbyPageOut(const char *why);
/* the page is doing something of its own (HOST, JOIN, LEAVE under way) */
int __cdecl port_LobbyPageBusy(void);

#endif
