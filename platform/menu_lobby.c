/* menu_lobby.c - the LOBBY page of the platform's menu (port_lobbypage.h), the same in every game
 * with internet lobbies: built each pass from what the lobby (net_lobby.c) and the link know: the
 * lobby's name and address, its members with their round trips (the owner can remove one: REMOVE
 * NAME? then Enter again), the input delay and the route, the direct connections answer; then
 * START RACE (the owner, with someone to race), and where the game can open and close its link
 * (Hydro's and Offroad's attract mode) HOST A GAME, JOIN, PASSWORD, LEAVE, and the lobby server's
 * games (CREATE A GAME, the listed ones, joined; a LOCKED one asks for the password first), as
 * port_hydro/docs/net_lobby.md tells. A guest in a lobby that allows direct connections is first asked
 * whether the others may see its address (USE DIRECT, USE RELAY, CANCEL), in place of the page;
 * the page opens by itself for that, and the first time the game lets it in a lobby.
 *
 * Also the lobby's work between frames (port_LobbyPagePass): HOST, JOIN and LEAVE done a pass
 * after the page shows them under way; out of a lobby the server ended (port_LobbyPageOut).
 * What it needs of the game comes through PortLobbyGame. Moved from Port Hydro's lobby_sdl.c.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "port_menu.h"
#include "port_lobbypage.h"

int __cdecl port_LobbyMode(void);  /* 0 none, 1 hosts, 2 joins, 3 a server's */
int __cdecl port_LobbyIn(void);
int __cdecl port_LobbyGone(void);
int __cdecl port_LobbyServerGiven(void);
int __cdecl port_LobbyMemberPresent(int unit);
const char *__cdecl port_LobbyMemberName(int unit);
int __cdecl port_LobbyOwner(void);
int __cdecl port_LobbyMyUnit(void);
const char *__cdecl port_LobbyName(void);
const char *__cdecl port_LobbyAddress(void);
int __cdecl port_NetPeerRttMs(int unit);
int __cdecl port_NetDirectRoute(int unit);  /* 0 relayed, 1 direct, 2 trying */
int __cdecl port_LobbyDirectState(void);    /* -1 none, 0 ask, 1 yes, 2 no, 3 host */
void __cdecl port_LobbyDirectAnswer(int yes);
int __cdecl port_LobbyRemove(int unit);
int __cdecl port_LobbyRemoving(void);
int __cdecl port_UpnpState(char *external, int cap, int *code);
void __cdecl port_LobbySetPassword(const char *password);
int __cdecl port_LobbyPasswordLength(void);
int __cdecl port_LobbyStartRace(void);
int __cdecl port_LobbyStarting(void);
int __cdecl port_LobbyChoose(int mode, const char *address);
void __cdecl port_LobbyBrowse(void);
int __cdecl port_LobbyBrowseState(void);  /* 0 none, 1 asking, 2 answered, 3 no answer, 4 no such server */
unsigned int __cdecl port_LobbyBrowseGet(int i, char *name, int nameCap, int *clients, int *max, int *password,
                                         int *more);
const char *__cdecl port_NetFailReason(void);

enum {
    ACT_HOST = 1, ACT_JOIN, ACT_CREATE, ACT_LEAVE, ACT_PICK  /* ACT_PICK + i: the listed game i */
};
#define LISTED 6  /* net_lobby.c's LOBBY_BROWSE_MAX */
#define LINES 24

static int s_action, s_actionWait;  /* chosen: done once the page has shown it under way */
static char s_why[48];   /* why the last HOST, JOIN or CREATE failed */
static char s_out[48];   /* why the last lobby ended by itself (port_LobbyPageOut) */
static int s_askAgain;   /* DIRECT CONNECTIONS: OFF chosen: the question again */
static int s_confirm = -1;  /* the unit REMOVE NAME? asks about */
static unsigned int s_pickId[LISTED];
static int s_locked[LISTED];
static char s_listValue[LISTED][24];  /* the listed games' players and LOCKED or FULL */
static char s_line[LINES][48];
static int s_lines;

static const PortLobbyGame *s_game;

void __cdecl port_LobbyPageSet(const PortLobbyGame *game)
{
    s_game = game;
}

int __cdecl port_LobbyPageBusy(void)
{
    return s_action != 0;
}

static int lobby_Attract(void)
{
    return s_game->atRest();
}

static const char *lobby_Line(const char *fmt, ...)
{
    char *line = s_line[s_lines < LINES - 1 ? s_lines++ : s_lines];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(s_line[0]), fmt, ap);
    va_end(ap);
    return line;
}

/* ---- the items' own -------------------------------------------------------------------------- */

static void __cdecl lobby_Do(int what, int dir)
{
    if (dir || s_action)
        return;
    s_action = what;
    s_actionWait = 2;  /* drawn under way first: joining can take seconds */
}

static void __cdecl lobby_Start(int arg, int dir)
{
    (void)arg;
    if (!dir && !port_LobbyStarting())
        port_LobbyStartRace();  /* the menu closes as the race starts (wpr_banker.c) */
}

static void __cdecl lobby_Refresh(int arg, int dir)
{
    (void)arg;
    if (!dir)
        port_LobbyBrowse();
}

/* the owner's other members: Enter asks REMOVE NAME?, Enter again removes */
static void __cdecl lobby_Member(int unit, int dir)
{
    if (dir)
        return;
    if (s_confirm == unit) {
        port_LobbyRemove(unit);  /* REMOVING NAME until the server has */
        s_confirm = -1;
    } else if (port_LobbyRemoving() < 0) {
        s_confirm = unit;
    }
}

/* DIRECT CONNECTIONS: ON is taken back at once; OFF asks again */
static void __cdecl lobby_Direct(int arg, int dir)
{
    (void)arg;
    if (dir)
        return;
    if (port_LobbyDirectState() == 1)
        port_LobbyDirectAnswer(0);
    else
        s_askAgain = 1;
}

/* the question's USE DIRECT (1) and USE RELAY (0) */
static void __cdecl lobby_Answer(int yes, int dir)
{
    if (dir)
        return;
    port_LobbyDirectAnswer(yes);
    s_askAgain = 0;
}

static const char *__cdecl lobby_PassText(int arg)
{
    static char stars[32];
    int n = port_LobbyPasswordLength(), i;

    (void)arg;
    if (n == 0)
        return "NONE";
    for (i = 0; i < n && i < 24; i++)
        stars[i] = '*';
    stars[i] = 0;
    return stars;
}

static int __cdecl lobby_PassTyped(int arg, const char *text)
{
    port_LobbySetPassword(text);
    /* a LOCKED game asked for it (arg its ACT_PICK): joined now */
    if (arg && text[0] && !s_action) {
        s_action = arg;
        s_actionWait = 2;
    }
    return 1;
}

/* ---- the page ---------------------------------------------------------------------------------- */

typedef struct {
    PortMenuItem *items;
    int n, max;
} Build;

static PortMenuItem *lobby_Add(Build *b, const char *label)
{
    static PortMenuItem spare;

    if (b->n >= b->max) {
        memset(&spare, 0, sizeof(spare));
        return &spare;
    }
    memset(&b->items[b->n], 0, sizeof(PortMenuItem));
    b->items[b->n].label = label;
    b->items[b->n].setting = -1;
    return &b->items[b->n++];
}

static void lobby_Text(Build *b, const char *text)
{
    lobby_Add(b, text)->line = 1;
}

static void lobby_Gap(Build *b)
{
    lobby_Add(b, NULL);
}

static void lobby_Choice(Build *b, const char *label, void(__cdecl *step)(int, int), int arg)
{
    PortMenuItem *it = lobby_Add(b, label);

    it->step = step;
    it->arg = arg;
    it->enterOnly = 1;
}

/* a member's round trip, and DIRECT when it's reached in one hop */
static const char *__cdecl lobby_MemberValue(int u)
{
    static char value[8][24];
    int rtt = port_NetPeerRttMs(u);

    if (u < 0 || u >= 8 || u == port_LobbyMyUnit())
        return NULL;
    if (rtt < 0)
        snprintf(value[u], sizeof(value[u]), "-- MS");
    else
        snprintf(value[u], sizeof(value[u]), "%d MS", rtt > 9999 ? 9999 : rtt);
    if (port_NetDirectRoute(u) == 1)
        strcat(value[u], "  DIRECT");
    return value[u];
}

/* the question's CANCEL (Back's too, port_LobbyPageBack): out of the lobby as LEAVE THE LOBBY */
static void __cdecl lobby_Cancel(int arg, int dir)
{
    (void)arg;
    if (dir || s_action)
        return;
    lobby_Do(ACT_LEAVE, 0);
    printf("port: lobby: direct connections question: CANCEL, leaving the lobby\n");
}

/* 1 while the page asks whether this machine agrees to direct connections */
static int lobby_Asking(void)
{
    int state = port_LobbyDirectState();

    if (state != 2)
        s_askAgain = 0;
    return state == 0 || (state == 2 && s_askAgain);
}

static int lobby_CanCancel(void)
{
    return port_LobbyDirectState() == 0 && lobby_Attract() && s_action != ACT_LEAVE;
}

/* the direct connections question, in place of the page */
static void lobby_Ask(Build *b)
{
    lobby_Text(b, "THIS HOST USES DIRECT CONNECTIONS");
    lobby_Text(b, "FOR LOWER LATENCY.");
    lobby_Gap(b);
    lobby_Text(b, "THE OTHER PLAYERS WILL SEE");
    lobby_Text(b, "YOUR IP ADDRESS.");
    lobby_Text(b, "ONLY CONTINUE IF YOU TRUST THEM.");
    lobby_Gap(b);
    lobby_Choice(b, "USE DIRECT (LESS SAFE)", lobby_Answer, 1);
    lobby_Choice(b, "USE RELAY (SAFER)", lobby_Answer, 0);
    b->items[b->n - 1].prefer = 1;
    if (s_action == ACT_LEAVE)
        lobby_Text(b, "LEAVING");
    else if (lobby_CanCancel())
        lobby_Choice(b, "CANCEL", lobby_Cancel, 0);
}

static const char *__cdecl lobby_ListValue(int arg)
{
    int i = arg - ACT_PICK;

    return i >= 0 && i < LISTED ? s_listValue[i] : NULL;
}

/* the lobby server's part (LOBBY SERVER set, out of a lobby, where the link can be opened) */
static void lobby_Server(Build *b)
{
    const char *server = s_game->lobbyServer();
    int i, state, clients, max, password, more = 0, shown = 0;
    char name[32], *p, *line;
    unsigned int id;

    if (!server[0])
        return;
    lobby_Gap(b);
    line = (char *)lobby_Line("ON %s", server);
    for (p = line; *p; p++)
        *p = (char)toupper((unsigned char)*p);
    lobby_Text(b, line);
    lobby_Choice(b, "CREATE A GAME", lobby_Do, ACT_CREATE);
    state = port_LobbyBrowseState();
    if (state == 3 || state == 4) {
        lobby_Text(b, state == 3 ? "THE LOBBY SERVER DIDN'T ANSWER" : "NO SUCH LOBBY SERVER");
    } else if (state == 1 || state == 2) {
        for (i = 0; i < LISTED; i++) {
            id = port_LobbyBrowseGet(i, name, sizeof(name), &clients, &max, &password, &more);
            if (id == 0)
                break;
            for (p = name; *p; p++)
                *p = isalnum((unsigned char)*p) || *p == '.' || *p == '-' ? (char)toupper((unsigned char)*p) : ' ';
            s_pickId[i] = id;
            s_locked[i] = password;
            line = (char *)lobby_Line("%.20s", name);
            snprintf(s_listValue[i], sizeof(s_listValue[i]), "%d/%d%s", clients, max,
                     password ? "  LOCKED" : clients >= max ? "  FULL" : "");
            if (clients >= max) {
                PortMenuItem *it = lobby_Add(b, line);

                it->line = 1;
                it->text = lobby_ListValue;
                it->arg = ACT_PICK + i;
            } else if (password && port_LobbyPasswordLength() == 0) {
                /* LOCKED, no password yet: typed first, the game joined on Enter */
                PortMenuItem *it = lobby_Add(b, line);

                it->type = PORT_MENU_TYPE_SECRET;
                it->typeMax = 24;
                it->typed = lobby_PassTyped;
                it->arg = ACT_PICK + i;
                it->hint = "ENTER: TYPE ITS PASSWORD";
                it->text = lobby_ListValue;
            } else {
                lobby_Choice(b, line, lobby_Do, ACT_PICK + i);
                b->items[b->n - 1].text = lobby_ListValue;
            }
            shown++;
        }
        if (more > 0)
            lobby_Text(b, lobby_Line("AND %d MORE", more));
        if (state == 2 && shown == 0)
            lobby_Text(b, "NO GAMES ON THE SERVER");
    }
    if (state == 1)
        lobby_Text(b, "ASKING THE SERVER");
    else
        lobby_Choice(b, "REFRESH", lobby_Refresh, 0);
}

const char *__cdecl port_LobbyPageTitle(void)
{
    return lobby_Asking() ? "DIRECT CONNECTIONS" : "LOBBY";
}

int __cdecl port_LobbyPageBuild(PortMenuItem *items, int max)
{
    Build b = { items, 0, max };
    int u, rtt, worst, count = 0, mine = port_LobbyMyUnit(), owner = port_LobbyOwner(), host = port_LobbyMode() == 1;
    const PortMenuItem *picked = port_MenuPicked();

    s_lines = 0;
    /* REMOVE NAME? holds only while its line is picked */
    if (s_confirm >= 0 && !(picked && picked->step == lobby_Member && picked->arg == s_confirm))
        s_confirm = -1;
    if (lobby_Asking()) {
        lobby_Ask(&b);
        return b.n;
    }
    if (!port_LobbyIn()) {
        lobby_Text(&b, "NOT IN A LOBBY");
        if (s_why[0])
            lobby_Text(&b, s_why);
        else if (s_out[0])
            lobby_Text(&b, s_out);
        else if (port_LobbyMode() != 0)
            lobby_Text(&b, port_LobbyGone() == 3   ? "REMOVED FROM THE LOBBY"
                           : port_LobbyGone() == 4 ? (port_LobbyServerGiven() ? "DROPPED BY THE LOBBY SERVER"
                                                                              : "DROPPED BY THE HOST")
                           : port_LobbyGone() == 1 ? "THE LOBBY CLOSED"
                           : host                  ? "HOSTING FAILED AT THE START"
                                                   : "JOINING FAILED AT THE START");
        else if (s_game->netActive())
            lobby_Text(&b, "LAN PLAY IS ON");
    } else {
        lobby_Text(&b, lobby_Line("%s", port_LobbyName()));
        if (host)
            lobby_Text(&b, lobby_Line("JOIN AT %s", port_LobbyAddress()));
        else
            lobby_Text(&b, lobby_Line("%s %s", port_LobbyServerGiven() ? "ON" : "HOST", port_LobbyAddress()));
        if (host) {
            /* OPEN ROUTER PORT: how the router took it (net_upnp.c) */
            char ext[48];
            const char *colon = strchr(port_LobbyAddress(), ':');
            int code, state = port_UpnpState(ext, sizeof(ext), &code);

            if (state == 1)
                lobby_Text(&b, "ROUTER: OPENING THE PORT");
            else if (state == 2 && ext[0])
                lobby_Text(&b, lobby_Line("ONLINE: JOIN AT %s%s", ext, colon ? colon : ""));
            else if (state == 2)
                lobby_Text(&b, "ROUTER: PORT OPEN");
            else if (state == 3)
                lobby_Text(&b, "ROUTER: NO UPNP ANSWER");
            else if (state == 4)
                lobby_Text(&b, lobby_Line("ROUTER REFUSED UPNP: ERROR %d", code));
            else if (state == 5)
                lobby_Text(&b, "ROUTER HAS NO PUBLIC ADDRESS");
            else if (state == 6)
                lobby_Text(&b, "ANOTHER PC HAS THE ROUTER PORT");
        }
        lobby_Gap(&b);
        for (u = 0; u < 8; u++) {  /* the link's eight units */
            const char *name, *line;
            PortMenuItem *it;

            if (!port_LobbyMemberPresent(u))
                continue;
            count++;
            name = port_LobbyMemberName(u);
            if (!name)
                name = "";
            if (u == port_LobbyRemoving())
                line = lobby_Line("REMOVING %s", name);
            else if (u == s_confirm)
                line = lobby_Line("REMOVE %s? ENTER AGAIN", name);
            else
                line = lobby_Line("%d  %s  %s", u + 1, name, u == mine ? "(YOU)" : u == owner ? "(HOST)" : "");
            it = lobby_Add(&b, line);
            it->arg = u;
            it->text = lobby_MemberValue;  /* its round trip in the value column */
            if (mine == owner && u != mine) {
                it->step = lobby_Member;  /* the owner's other members, to remove */
                it->enterOnly = 1;
                it->hint = "ENTER: REMOVE FROM THE LOBBY";
            } else {
                it->line = 1;
            }
        }
        if (count < 2)
            lobby_Text(&b, "WAITING FOR PLAYERS");
        lobby_Gap(&b);
        rtt = s_game->delayPreview(&worst);
        lobby_Text(&b, lobby_Line("INPUT DELAY: %d FRAME%s", rtt, rtt == 1 ? "" : "S"));
        if (s_game->rollback) {
            int rb = s_game->rollback();

            lobby_Text(&b, rb ? lobby_Line("ROLLBACK: %d FRAME%s", rb, rb == 1 ? "" : "S") : "ROLLBACK: OFF");
        }
        lobby_Text(&b, port_LobbyServerGiven() ? "THROUGH THE LOBBY SERVER"
                       : host                  ? "THROUGH THIS PC"
                                               : "THROUGH THE HOST'S PC");
        if (port_LobbyDirectState() == 3)
            lobby_Text(&b, "GUESTS MAY CONNECT DIRECTLY");
        else if (port_LobbyDirectState() == 1 || port_LobbyDirectState() == 2)
            lobby_Choice(&b, port_LobbyDirectState() == 1 ? "DIRECT CONNECTIONS: ON" : "DIRECT CONNECTIONS: OFF",
                         lobby_Direct, 0);
        if (count >= 2 && s_game->howToStart)
            lobby_Text(&b, s_game->howToStart);
        else if (count >= 2 && mine != owner)
            lobby_Text(&b, "THE HOST STARTS THE RACE");
    }
    lobby_Gap(&b);
    if (port_LobbyIn() && count >= 2 && mine == owner && !s_game->playing() && !s_game->howToStart) {
        if (port_LobbyStarting()) {
            lobby_Text(&b, "STARTING");
        } else {
            lobby_Choice(&b, "START RACE", lobby_Start, 0);
            b.items[b.n - 1].prefer = 1;
        }
    }
    if (s_action) {
        lobby_Text(&b, s_action == ACT_LEAVE                            ? "LEAVING"
                       : s_action == ACT_HOST || s_action == ACT_CREATE ? "HOSTING"
                                                                        : "CONNECTING");
    } else if (lobby_Attract()) {
        if (!port_LobbyIn()) {
            const char *addr = s_game->connectTo();
            PortMenuItem *it;

            lobby_Choice(&b, "HOST A GAME", lobby_Do, ACT_HOST);
            if (addr[0])
                lobby_Choice(&b, lobby_Line("JOIN %s", addr), lobby_Do, ACT_JOIN);
            else
                lobby_Text(&b, "JOIN: CONNECT TO HOST IN MULTIPLAYER");
            it = lobby_Add(&b, "PASSWORD");
            it->text = lobby_PassText;
            it->type = PORT_MENU_TYPE_SECRET;
            it->typeMax = 24;
            it->typed = lobby_PassTyped;
        }
        if (s_game->netActive())
            lobby_Choice(&b, port_LobbyIn() || port_LobbyMode() != 0 ? "LEAVE THE LOBBY" : "LEAVE LAN PLAY", lobby_Do,
                         ACT_LEAVE);
        if (!port_LobbyIn() && !s_game->netActive())
            lobby_Server(&b);
    } else if (!s_game->playing() && !(port_LobbyIn() && count >= 2)) {
        lobby_Text(&b, "HOST OR JOIN FROM THE TITLE");
    }
    return b.n;
}

/* the page opens: what's under the cursor and why the last try failed start again; the lobby
   server's list asked for */
void __cdecl port_LobbyPageEnter(void)
{
    s_why[0] = 0;
    s_confirm = -1;
    if (!port_LobbyIn() && s_game->lobbyServer()[0])
        port_LobbyBrowse();
}

/* Back on the page: off REMOVE NAME?; on the question, CANCEL (out of the lobby) where offered,
   else back to the page when DIRECT CONNECTIONS: OFF asked again, else the question left
   unanswered (asked again where the page opens by itself) */
int __cdecl port_LobbyPageBack(void)
{
    if (s_confirm >= 0) {
        s_confirm = -1;
        return 1;
    }
    if (!lobby_Asking())
        return 0;
    if (s_action)
        return 1;
    if (lobby_CanCancel()) {
        lobby_Cancel(0, 0);
        return 1;
    }
    if (s_askAgain) {
        s_askAgain = 0;  /* still OFF: back to the page, on DIRECT CONNECTIONS */
        port_MenuPickNext(lobby_Direct, 0);
        return 1;
    }
    return 0;
}

/* ---- between frames -------------------------------------------------------------------------- */

/* the chosen HOST, JOIN, CREATE, a listed game or LEAVE, done */
static void lobby_Act(int action)
{
    int ok = 1;

    s_why[0] = 0;
    s_out[0] = 0;
    if (action == ACT_HOST) {
        port_LobbyChoose(1, NULL);
    } else if (action == ACT_JOIN) {
        port_LobbyChoose(2, s_game->connectTo());
    } else if (action == ACT_CREATE) {
        ok = port_LobbyChoose(3, NULL);
    } else if (action >= ACT_PICK && action < ACT_PICK + LISTED) {
        char id[16];

        snprintf(id, sizeof(id), "%u", s_pickId[action - ACT_PICK]);
        ok = port_LobbyChoose(4, id);
    }
    if (!ok) {
        snprintf(s_why, sizeof(s_why), "NO SUCH LOBBY SERVER");
        port_LobbyChoose(0, NULL);
    } else {
        int leaveLan = action == ACT_LEAVE && port_LobbyMode() == 0 && !port_LobbyIn();

        ok = s_game->relink(action != ACT_LEAVE);
        if (!ok && action != ACT_LEAVE)
            snprintf(s_why, sizeof(s_why), "%s", port_NetFailReason());
        /* LEAVE LAN PLAY: the game's LAN setting off, or it would bring LAN play back */
        if (leaveLan && s_game->lanLeft)
            s_game->lanLeft();
    }
    if (action == ACT_LEAVE || (!ok && action != ACT_HOST && action != ACT_JOIN))
        port_LobbyChoose(0, NULL);
    if (action == ACT_LEAVE || !ok)
        port_LobbyBrowse();  /* out of a lobby again: the server's list as it is now */
    printf("port: lobby page: %s %s\n",
           action == ACT_HOST     ? "host"
           : action == ACT_JOIN   ? "join"
           : action == ACT_CREATE ? "create"
           : action == ACT_LEAVE  ? "leave"
                                  : "join listed",
           ok ? "done" : s_why);
    fflush(stdout);
}

/* The server said this machine is out of its lobby (closed, removed, dropped): off the link as
   LEAVE THE LOBBY, alone, why kept for the page. Only where the game can close its link (atRest),
   and not while the page is doing something of its own; 1 once done. */
int __cdecl port_LobbyPageOut(const char *why)
{
    if (!s_game || s_action || !lobby_Attract())
        return 0;
    snprintf(s_out, sizeof(s_out), "%s", why);
    port_LobbyChoose(0, NULL);
    s_game->relink(0);
    port_LobbyBrowse();
    printf("port: lobby: out of the lobby (%s): playing alone\n", why);
    fflush(stdout);
    return 1;
}

/* each pass, between frames */
void __cdecl port_LobbyPagePass(void)
{
    static int opened;

    if (!s_game || !s_game->up())
        return;  /* the game's states aren't up yet */
    if (s_action && --s_actionWait <= 0) {
        int action = s_action;

        s_action = 0;
        lobby_Act(action);
    }
    /* the page opens by itself the first time it may in a lobby (the waiting room, where the owner
       starts the race: the game runs on behind it; a lobby joined from the page has shown it already;
       not in a game that starts its races on its own screens, howToStart), and whenever the direct
       connections question waits */
    if (port_LobbyIn() && port_MenuPage() == s_game->page)
        opened = 1;
    if (s_game->opensHere() && port_MenuPage() < 0 && ((!opened && port_LobbyIn() && !s_game->howToStart) || port_LobbyDirectState() == 0)) {
        opened = 1;
        port_MenuOpenPage(s_game->page, 1);
    }
}
