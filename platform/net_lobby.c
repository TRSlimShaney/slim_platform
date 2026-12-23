/* net_lobby.c - the internet lobby's client (DECOMP_PLAN.md, Phase 11 item 6; docs/net_lobby.md).
 *
 * The lobby server is HydroThunderOnline's master and relay (htmaster, built with the port from
 * its own files: cmake/deps.cmake). This is the port's own client for it. With --lobby-server
 * and --lobby-create or --lobby-join, port_NetOpen (net_udp.c) doesn't probe for a unit on the LAN:
 * it creates or joins a lobby here, takes the lobby's unit as the link's unit, and from then on
 * sends every game message through the relay, wrapped in the relay's envelope with net_udp.c's own
 * header inside. The link's rules (net_link.c, statemgr.c) don't change: the lobby only replaces
 * the LAN's broadcasts with a server that forwards to the lobby's members.
 *
 * Everything goes over net_udp.c's one socket, so the server sees one address for this member
 * (docs/net_lobby.md, "Overview"). Creating and joining run before the socket's reading thread
 * starts, waiting for their answers here; after that the reading thread hands this file the
 * server's control messages (lobby_Control) and sends the keepalives (lobby_Tick).
 *
 * Hosting (--lobby-host NAME): the same lobby server runs on a thread of this game (lobby.c in its
 * LAN mode, which keeps one lobby and lets only this PC create it), on UDP 27960 or the next free
 * of 27960-27963, and this game creates its lobby through 127.0.0.1 like any client. Guests join
 * with --lobby-join HOST[:PORT] (no --lobby-server): the host's one lobby. The host's router has to
 * let them in (UDP 27960); and the relay runs in the host's game, so when the host quits, the
 * lobby and any race in it end for everyone.
 *
 * The input delay: a lobby carries one for all its members (docs/net_lobby.md). The port takes it
 * as the least delay: each member asks for what its measured round trips need, and no less
 * (port_NetSetDelayAuto, src/net_link.c, which sends it with the seed; the race takes the largest).
 * A lobby created here carries 1, or --net-delay's number, which also fixes the creator's own.
 *
 * The LOBBY page (platform/menu_lobby.c, every game's; DECOMP_PLAN.md Phase 11 item 9) reads what the last
 * "members" message said (port_LobbyMemberPresent, port_LobbyOwner), the lobby's name and how it is
 * reached (port_LobbyName, port_LobbyAddress). A name changed while in the lobby (PLAYER NAME,
 * port_LobbySetPlayerName) goes out at once with a keepalive, which renames the member.
 *
 * Starting a race: the owner's START RACE (the LOBBY page) sends startGame; every member's game
 * then starts as if its player had pressed start (port_LobbyTakeStart). Pressing start on the
 * title still starts one too, as a linked arcade game does.
 * The LOBBY page's HOST A GAME and JOIN choose a lobby while the game runs (port_LobbyChoose);
 * statemgr_PortRelink then opens it as start-up would, and closes it for LEAVE.
 * The lobby-server setting (LOBBY SERVER, port_LobbySetServerName) names a dedicated server: the
 * page lists its lobbies (port_LobbyBrowse, on a thread of its own so the frame goes on while
 * the server answers), joins one by its number and creates one named after the player
 * (port_LobbyChoose's modes 3 and 4).
 * The page's PASSWORD sets --lobby-password's for the run (port_LobbySetPassword): a lobby hosted
 * or created then has it, and joining answers a lobby's challenge with it.
 * The owner's REMOVE (port_LobbyRemove) sends the port's own kick (the server's lobby.c takes it
 * from cmake/deps.cmake's change), resent until "members" no longer has the member; the member
 * removed gets "kicked <token> removed" (port_LobbyGone 3). A member the server dropped for 15 s
 * of silence gets "kicked <token> timeout" (the port's change too: at the drop, and in answer to
 * its next message), port_LobbyGone 4: DROPPED BY THE LOBBY SERVER (or THE HOST), where it
 * used to read as the lobby closing.
 * Direct connections (DECOMP_PLAN.md Phase 11 item 7; docs/port.md, "Direct connections"): the
 * connections setting (CONNECTIONS, port_LobbySetDirect) makes a lobby hosted or created here
 * allow them ("direct" in createLobby, the port's server's change). A member that agrees sends the
 * port's "direct <token> 1" (with each keepalive, so a lost one heals, and the server answers it
 * with a fresh list), and gets "peers": the other members who agreed, at their addresses, which go
 * to net_udp.c (net_DirectSet) to connect to. A guest of such a lobby is asked first
 * (port_LobbyDirectState 0: the LOBBY page's question, port_LobbyDirectAnswer); until it says yes
 * nothing is sent, and the server never gives its address to anyone. The creator on a dedicated
 * server chose it, so it agrees; a hosting game's own client takes no part, as its guests reach it
 * in one hop already (the server runs in it). Taking it back ("direct <token> 0") puts this
 * machine's pairs back on the relay; the others learn it from their next "peers".
 * Not yet: chat, and SRV lookups.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "htnet_proto.h"
#include "lobby.h"
#include "sha256.h"
#include "scalefx_game.h"
#include "net_lobby.h"

#define LOBBY_TRIES 10           /* a request is sent this often, */
#define LOBBY_RETRY_MS 500       /* this far apart, before giving up */
#define LOBBY_DEFAULT_DELAY 1    /* frames: the least; the round trips decide the rest */

void __cdecl port_NetSetDelayAuto(int frames);  /* src/net_link.c */

static struct sockaddr_in s_server;
static int s_haveServer;
static char s_create[HTNET_LOBBY_LEN];   /* --lobby-create NAME */
static char s_join[64];                  /* --lobby-join ID|NAME */
static char s_password[64];              /* --lobby-password */
static char s_player[HTNET_NAME_LEN] = "PLAYER";
static int s_size = SCALEFX_NET_UNITS;           /* --lobby-size 2-8 */
static int s_lobbyDelay = LOBBY_DEFAULT_DELAY;  /* --net-delay, for a lobby created here */
static int s_lobbyDelayFixed;                   /* --net-delay N given: keep it */
static char s_hostName[HTNET_LOBBY_LEN];     /* --lobby-host NAME */
static int s_hostPort = HTNET_LAN_PORT;  /* --lobby-port */
static char s_serverName[64];            /* the lobby-server setting: HOST[:PORT], "" none */
static int s_connDirect;                 /* the connections setting: a lobby made here allows direct */
static int s_directPreset;               /* --lobby-direct: 0 ask, 1 accept, 2 decline */

/* the lobby server this game runs when hosting */
static LobbyServer *s_hosted;
static HANDLE s_hostThread;
static volatile LONG s_hostRunning;

/* the lobby this machine is in */
static int s_inLobby;
static unsigned int s_lobbyId;
static unsigned int s_token;
static int s_unit;
static unsigned short s_envSeq;
static unsigned int s_nonce;
static DWORD s_lastKeepalive;
static unsigned int s_keepSeq;
static unsigned int s_membersVer;
static volatile LONG s_kicked;
static char s_lobbyName[HTNET_LOBBY_LEN];   /* the joined infostring's hostname */
static char s_address[64];                  /* how guests reach it (port_LobbyAddress) */
static volatile LONG s_present;             /* the units the last "members" named (bits) */
static volatile LONG s_owner = -1;          /* the unit that may start a race */
static volatile LONG s_renamePending;       /* PLAYER NAME changed in the lobby: say so */
/* Starting a race (docs/net_lobby.md, "Starting a race"): the owner's START RACE asks for the
   lobby's start count plus 1 (startGame), resent until "members" shows it; every member, the owner
   too, starts when it sees the count go up: the game takes it as a press of start
   (port_LobbyTakeStart, wpr_banker_BuyAGame), within LOBBY_START_KEEP_MS. */
#define LOBBY_START_RESEND_MS 500
#define LOBBY_START_TRY_MS 5000
#define LOBBY_START_KEEP_MS 15000
static volatile LONG s_startCount = -1;     /* the last "members"' start; -1 none yet */
static volatile LONG s_startWant;           /* the count START RACE asked for; 0 none */
static volatile DWORD s_startWantAt;
static DWORD s_startSentAt;
static volatile LONG s_startPending;        /* a start the game hasn't taken */
/* REMOVE (port_LobbyRemove): the unit + 1 the owner asked to remove, 0 none; resent every half
   second until "members" no longer has it, for at most LOBBY_START_TRY_MS */
static volatile LONG s_removeWant;
static volatile DWORD s_removeWantAt;
static DWORD s_removeSentAt;
static volatile DWORD s_startAt;
/* direct connections (see the top): whether the lobby allows them, and this machine's answer */
#define LOBBY_DIRECT_ASK 0       /* port_LobbyDirectState: not answered yet (the page asks) */
#define LOBBY_DIRECT_YES 1
#define LOBBY_DIRECT_NO 2
#define LOBBY_DIRECT_HOST 3      /* this game hosts the lobby: its client takes no part */
static int s_lobbyDirect;
static volatile LONG s_direct = LOBBY_DIRECT_NO;
static volatile LONG s_directTell;      /* the answer changed: the reading thread tells the server */
static int s_directSaid;                /* the server was told yes once: keep telling it the answer */

/* HOST[:PORT] into *to (defaultPort without one); 0 if HOST doesn't resolve */
static int lobby_Resolve(const char *spec, int defaultPort, struct sockaddr_in *to)
{
    char host[256];
    const char *colon = strrchr(spec, ':');
    size_t n = colon ? (size_t)(colon - spec) : strlen(spec);
    struct addrinfo hints, *res;
    WSADATA wsa;

    if (n == 0 || n >= sizeof(host))
        return 0;
    memcpy(host, spec, n);
    host[n] = 0;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0)
        return 0;
    *to = *(struct sockaddr_in *)res->ai_addr;
    to->sin_port = htons((unsigned short)(colon ? atoi(colon + 1) : defaultPort));
    freeaddrinfo(res);
    return 1;
}

static int s_serverGiven;  /* --lobby-server given (port_LobbyServerGiven) */

/* --lobby-server HOST[:PORT] (a dedicated server); 0 if HOST doesn't resolve */
int __cdecl port_LobbySetServer(const char *spec)
{
    if (!lobby_Resolve(spec, HTNET_MASTER_PORT, &s_server))
        return 0;
    s_haveServer = 1;
    s_serverGiven = 1;
    return 1;
}

/* The LOBBY page's HOST A GAME (mode 1), JOIN (mode 2, a host's address), and on the lobby
   server (the lobby-server setting) CREATE A GAME (mode 3, a lobby named after the player) and a
   listed lobby (mode 4, its number in address): what the next port_NetOpen does, as --lobby-host
   SCALEFX_GAME_NAME, --lobby-join ADDRESS, or --lobby-server with --lobby-create or --lobby-join would at
   start-up. What the last lobby left (a name being created, the host's loopback server) is
   cleared. 0 if the lobby server's name doesn't resolve (modes 3 and 4). */
static volatile DWORD s_heardAt;  /* (below, with port_LobbyGone) */
void __cdecl port_LobbySetHost(const char *name);
void __cdecl port_LobbySetJoin(const char *lobby);
void __cdecl port_LobbySetCreate(const char *name);

int __cdecl port_LobbyChoose(int mode, const char *address)
{
    s_hostName[0] = 0;
    s_join[0] = 0;
    s_create[0] = 0;
    s_haveServer = 0;
    s_serverGiven = 0;
    s_address[0] = 0;
    s_lobbyName[0] = 0;
    InterlockedExchange(&s_present, 0);
    InterlockedExchange(&s_owner, -1);
    InterlockedExchange(&s_kicked, 0);
    s_heardAt = 0;
    s_lobbyDirect = 0;
    if (mode == 1) {
        port_LobbySetHost(SCALEFX_GAME_NAME);
    } else if (mode == 2 && address != NULL) {
        port_LobbySetJoin(address);
    } else if (mode == 3 || (mode == 4 && address != NULL)) {
        if (!s_serverName[0] || !lobby_Resolve(s_serverName, HTNET_MASTER_PORT, &s_server))
            return 0;
        s_haveServer = 1;
        s_serverGiven = 1;
        if (mode == 3)
            port_LobbySetCreate(s_player);
        else
            port_LobbySetJoin(address);
    }
    return 1;
}

/* --lobby-host NAME: host a lobby on this PC */
void __cdecl port_LobbySetHost(const char *name)
{
    snprintf(s_hostName, sizeof(s_hostName), "%s", name);
    ht_sanitize(s_hostName);
}

/* --lobby-port PORT: the first UDP port a hosted lobby tries (27960) */
void __cdecl port_LobbySetHostPort(int port)
{
    s_hostPort = port;
}

void __cdecl port_LobbySetCreate(const char *name)
{
    snprintf(s_create, sizeof(s_create), "%s", name);
    ht_sanitize(s_create);
}

void __cdecl port_LobbySetJoin(const char *lobby)
{
    snprintf(s_join, sizeof(s_join), "%s", lobby);
}

/* --lobby-password, the LOBBY page's PASSWORD ("" none) */
void __cdecl port_LobbySetPassword(const char *password)
{
    snprintf(s_password, sizeof(s_password), "%s", password ? password : "");
}

/* the password's length, for the page's stars (0 none) */
int __cdecl port_LobbyPasswordLength(void)
{
    return (int)strlen(s_password);
}

/* --player-name, PLAYER NAME (empty: PLAYER). In a lobby the next keepalive renames this member,
   which the reading thread sends at once (lobby_Tick). */
void __cdecl port_LobbySetPlayerName(const char *name)
{
    snprintf(s_player, sizeof(s_player), "%s", name && name[0] ? name : "PLAYER");
    ht_sanitize(s_player);
    if (s_inLobby)
        InterlockedExchange(&s_renamePending, 1);
}

/* --net-delay N: the input delay a lobby created here asks for */
void __cdecl port_LobbySetDelay(int frames)
{
    s_lobbyDelay = frames < 1 ? 1 : frames > 6 ? 6 : frames;
    s_lobbyDelayFixed = 1;
}

/* the connections setting: a lobby hosted or created here allows direct connections (1) or keeps
   everything on the relay (0); from the next lobby made */
void __cdecl port_LobbySetDirect(int on)
{
    s_connDirect = on != 0;
}

/* --lobby-direct ask|accept|decline: how a guest of a lobby that allows direct connections answers
   (ask: the LOBBY page asks the player; the others answer for it, for scripted runs) */
void __cdecl port_LobbySetDirectAnswer(int preset)
{
    s_directPreset = preset;
}

/* -1 when this machine's lobby doesn't allow direct connections (or none), else its answer:
   0 not given yet (the LOBBY page asks), 1 yes, 2 no, 3 this game hosts it (no part) */
int __cdecl port_LobbyDirectState(void)
{
    if (!s_inLobby || s_kicked || !s_lobbyDirect)
        return -1;
    return (int)s_direct;
}

/* The LOBBY page's question, answered (or its DIRECT CONNECTIONS line, which asks again for yes):
   yes, this machine's address may go to the other members who agree. No after yes takes it back
   and puts every pair back on the relay at once. */
void __cdecl port_LobbyDirectAnswer(int yes)
{
    LONG now = yes ? LOBBY_DIRECT_YES : LOBBY_DIRECT_NO;

    if (port_LobbyDirectState() < 0 || s_direct == LOBBY_DIRECT_HOST || InterlockedExchange(&s_direct, now) == now)
        return;
    if (!yes)
        net_DirectSet(NULL, 0);
    InterlockedExchange(&s_directTell, 1);
    printf("port: lobby: direct connections %s\n", yes ? "accepted" : "declined");
    fflush(stdout);
}

/* the other members, as the last "members" named them (bits by unit) */
unsigned int lobby_Others(void)
{
    return (unsigned int)s_present & ~(1u << s_unit);
}

/* --lobby-size 2-8; 0 if out of range */
int __cdecl port_LobbySetSize(int size)
{
    if (size < 2 || size > SCALEFX_NET_UNITS)
        return 0;
    s_size = size;
    return 1;
}

/* 1 when the link should go through a lobby rather than the LAN */
int lobby_Wanted(void)
{
    return s_hostName[0] || s_join[0] || (s_haveServer && s_create[0]);
}

/* what this run does with lobbies: 0 none (LAN play or alone), 1 hosts one (--lobby-host,
   ONLINE HOST), 2 joins (--lobby-join, --connect, CONNECT), 3 creates one on a server */
int __cdecl port_LobbyMode(void)
{
    if (s_hostName[0])
        return 1;
    if (s_join[0])
        return 2;
    if (s_haveServer && s_create[0])
        return 3;
    return 0;
}

static void lobby_HostLog(const char *fmt, ...)
{
    va_list ap;

    printf("port: host: ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static DWORD WINAPI lobby_HostThread(LPVOID unused)
{
    (void)unused;
    while (s_hostRunning)
        lobby_server_poll(s_hosted, 50);
    return 0;
}

/* this PC's LAN address (the first IPv4 address that isn't loopback or link-local), or "" */
static void lobby_LanAddress(char *out, size_t cap)
{
    char host[256];
    struct addrinfo hints, *res, *a;

    out[0] = 0;
    if (gethostname(host, sizeof(host)) != 0)
        return;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0)
        return;
    for (a = res; a != NULL; a = a->ai_next) {
        unsigned long ip = ntohl(((struct sockaddr_in *)a->ai_addr)->sin_addr.s_addr);

        if ((ip >> 24) == 127 || (ip >> 16) == 0xA9FE)
            continue;
        snprintf(out, cap, "%s", inet_ntoa(((struct sockaddr_in *)a->ai_addr)->sin_addr));
        break;
    }
    freeaddrinfo(res);
}

/* Start the lobby server on this PC (--lobby-host), and point the client at it */
static int lobby_HostStart(char *why, size_t whyCap)
{
    s_hosted = lobby_server_open(LOBBY_LAN, s_hostPort, HTNET_LAN_PORTS, 1, lobby_HostLog);
    if (s_hosted == NULL) {
        snprintf(why, whyCap, "CAN'T HOST: UDP PORTS %d-%d ARE IN USE", s_hostPort, s_hostPort + HTNET_LAN_PORTS - 1);
        return 0;
    }
    s_hostRunning = 1;
    s_hostThread = CreateThread(NULL, 0, lobby_HostThread, NULL, 0, NULL);
    memset(&s_server, 0, sizeof(s_server));
    s_server.sin_family = AF_INET;
    s_server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    s_server.sin_port = htons((unsigned short)lobby_server_port(s_hosted));
    s_haveServer = 1;
    snprintf(s_create, sizeof(s_create), "%s", s_hostName);
    {
        /* what the lobby page shows guests to type: this PC's LAN address, and the port if it
           isn't the one CONNECT TO HOST assumes (over the internet, the router's address) */
        char ip[32];

        lobby_LanAddress(ip, sizeof(ip));
        if (lobby_server_port(s_hosted) == HTNET_LAN_PORT)
            snprintf(s_address, sizeof(s_address), "%s", ip[0] ? ip : "THIS PC");
        else
            snprintf(s_address, sizeof(s_address), "%s:%d", ip[0] ? ip : "THIS PC", lobby_server_port(s_hosted));
    }
    printf("port: host: hosting '%s' on UDP port %d: guests join with CONNECT TO HOST (EXTRAS) or --connect, "
           "this PC's address%s\n",
           s_hostName, lobby_server_port(s_hosted), lobby_server_port(s_hosted) == HTNET_LAN_PORT ? "" : " and :<port>");
    fflush(stdout);
    port_UpnpOpen(lobby_server_port(s_hosted));  /* with OPEN ROUTER PORT on: net_upnp.c */
    return 1;
}

/* Stop the hosted server (its members are told they're out) */
static void lobby_HostStop(void)
{
    if (s_hosted == NULL)
        return;
    port_UpnpClose();  /* the router's port, if it was opened */
    s_hostRunning = 0;
    if (s_hostThread != NULL) {
        WaitForSingleObject(s_hostThread, 1000);
        CloseHandle(s_hostThread);
        s_hostThread = NULL;
    }
    lobby_server_close(s_hosted);
    s_hosted = NULL;
}

int lobby_Kicked(void)
{
    return s_kicked != 0;
}

/* What the main thread tells the player (win_sdl.c, Win_NetNotices): the reading thread only sets
   these. s_heardAt: GetTickCount when the server last sent anything (a control message, or a
   relayed datagram: lobby_Heard). s_names: the members' names by lobby unit (= link unit), the
   last each "members" message gave. */
#define LOBBY_LOST_MS 10000  /* the keepalive is acknowledged every 3 s */
static volatile DWORD s_heardAt;
static char s_names[HTNET_MAX_UNITS][HTNET_NAME_LEN];

void lobby_Heard(void)
{
    s_heardAt = GetTickCount();
}

/* 1 once the server has said this machine isn't in the lobby (the host closed the game, or the
   lobby closed); 3 the owner removed it; 4 the server dropped it for silence; 2 when it has said
   nothing for LOBBY_LOST_MS; 0 otherwise, and not in a lobby */
int __cdecl port_LobbyGone(void)
{
    if (!s_inLobby)
        return 0;
    if (s_kicked)
        return s_kicked == 2 ? 3 : s_kicked == 3 ? 4 : 1;  /* 3: the owner removed it; 4: dropped */
    if (s_heardAt && GetTickCount() - s_heardAt > LOBBY_LOST_MS)
        return 2;
    return 0;
}

/* 1 when this run's lobby is on a dedicated server (--lobby-server), 0 when it's a host's */
int __cdecl port_LobbyServerGiven(void)
{
    return s_serverGiven;
}

/* ms since the server last sent anything; 0 when not in a lobby */
unsigned int __cdecl port_LobbyQuietMs(void)
{
    if (!s_inLobby || !s_heardAt)
        return 0;
    return GetTickCount() - s_heardAt;
}

/* a member's name (unit 0-7), or NULL if the lobby hasn't named it */
const char *__cdecl port_LobbyMemberName(int unit)
{
    if (!s_inLobby || unit < 0 || unit >= HTNET_MAX_UNITS || !s_names[unit][0])
        return NULL;
    return s_names[unit];
}

/* 1 while this machine is in a lobby the server hasn't closed on it */
int __cdecl port_LobbyIn(void)
{
    return s_inLobby && !s_kicked;
}

/* 1 if the last "members" message named unit (0-7) */
int __cdecl port_LobbyMemberPresent(int unit)
{
    return s_inLobby && unit >= 0 && unit < HTNET_MAX_UNITS && (s_present & (1L << unit)) != 0;
}

/* The owner's START RACE: ask the server for the next start (lobby_Tick sends it). 1 if asked. */
int __cdecl port_LobbyStartRace(void)
{
    if (!s_inLobby || s_kicked || s_owner != s_unit || s_startCount < 0)
        return 0;
    s_startWantAt = GetTickCount();
    s_startSentAt = s_startWantAt - LOBBY_START_RESEND_MS;  /* at once */
    InterlockedExchange(&s_startWant, s_startCount + 1);
    printf("port: lobby: START RACE\n");
    return 1;
}

/* 1 while START RACE waits for the server */
int __cdecl port_LobbyStarting(void)
{
    return s_startWant != 0;
}

/* the game, where a player may start a game: 1, once, if the owner started a race lately */
int __cdecl port_LobbyTakeStart(void)
{
    if (!InterlockedExchange(&s_startPending, 0))
        return 0;
    return GetTickCount() - s_startAt < LOBBY_START_KEEP_MS;
}

/* the unit that may start a race (the lobby's owner), -1 if not known */
int __cdecl port_LobbyOwner(void)
{
    return s_inLobby ? (int)s_owner : -1;
}

/* this machine's unit in the lobby (0-7), -1 if not in one */
int __cdecl port_LobbyMyUnit(void)
{
    return s_inLobby ? s_unit : -1;
}

/* the lobby's name, as the game's font has it */
const char *__cdecl port_LobbyName(void)
{
    static char upper[HTNET_LOBBY_LEN];
    int i;

    for (i = 0; s_lobbyName[i] && i < (int)sizeof(upper) - 1; i++)
        upper[i] = (char)toupper((unsigned char)s_lobbyName[i]);
    upper[i] = 0;
    return upper;
}

/* how the lobby is reached: the host's address for guests to type (hosting), the host joined, or the
   server and the lobby's number */
const char *__cdecl port_LobbyAddress(void)
{
    return s_address;
}

/* ------------------------------------------------------------------------------------------- */

static void lobby_SendTextTo(SOCKET s, const struct sockaddr_in *to, const char *text)
{
    unsigned char pkt[HTNET_MAX_DATAGRAM];
    int n = ht_oob_build(pkt, sizeof(pkt), text);

    sendto(s, (const char *)pkt, n, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void lobby_SendText(SOCKET s, const char *text)
{
    lobby_SendTextTo(s, &s_server, text);
}

static int lobby_IsAddress(const struct sockaddr_in *from, const struct sockaddr_in *server)
{
    return from->sin_addr.s_addr == server->sin_addr.s_addr && from->sin_port == server->sin_port;
}

static int lobby_FromServer(const struct sockaddr_in *from)
{
    return lobby_IsAddress(from, &s_server);
}

/* Wait up to ms for a control message from the server whose first word is one of want (a
   space-separated list) and, if nonce isn't NULL, whose second word is nonce. Its command line
   goes to line, its infostring to info. 1 if one came. */
static int lobby_Await(SOCKET s, int ms, const char *want, const char *nonce, char *line, size_t lineCap,
                       char *info, size_t infoCap)
{
    unsigned char pkt[HTNET_MAX_DATAGRAM + 64];
    struct sockaddr_in from;
    int fromLen, n;
    DWORD start = GetTickCount();
    fd_set set;
    struct timeval wait;
    const char *inf;
    char cmd[64], arg[64];

    while ((int)(GetTickCount() - start) < ms) {
        FD_ZERO(&set);
        FD_SET(s, &set);
        wait.tv_sec = 0;
        wait.tv_usec = 20000;
        if (select(0, &set, NULL, NULL, &wait) <= 0)
            continue;
        fromLen = sizeof(from);
        n = recvfrom(s, (char *)pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &fromLen);
        if (n <= 0 || !lobby_FromServer(&from) || !ht_oob_parse(pkt, n, line, lineCap, &inf))
            continue;
        cmd[0] = arg[0] = 0;
        sscanf(line, "%63s %63s", cmd, arg);
        if (strstr(want, cmd) == NULL || (nonce != NULL && strcmp(arg, nonce) != 0))
            continue;
        snprintf(info, infoCap, "%s", inf);
        return 1;
    }
    return 0;
}

/* Send text and wait for an answer (see lobby_Await), resending as docs/net_lobby.md says the
   client must: every request that matters is safe to repeat */
static int lobby_Request(SOCKET s, const char *text, const char *want, const char *nonce, char *line,
                         size_t lineCap, char *info, size_t infoCap)
{
    int i;

    for (i = 0; i < LOBBY_TRIES; i++) {
        lobby_SendText(s, text);
        if (lobby_Await(s, LOBBY_RETRY_MS, want, nonce, line, lineCap, info, infoCap))
            return 1;
    }
    return 0;
}

/* The lobbies on server (getserversInfo): calls each(info, ctx) for every lobby's infostring
   until it returns nonzero. Returns that value, 0 when it never did, or -1 with no answer. */
static int lobby_ForEach(SOCKET s, const struct sockaddr_in *server, int (*each)(const char *info, void *ctx),
                         void *ctx)
{
    char text[64], challenge[16], line[HTNET_MAX_DATAGRAM + 1], info[HTNET_MAX_DATAGRAM + 1];
    char *p, *nl;
    int i, page, last, got = -1, result = 0;
    unsigned char pkt[HTNET_MAX_DATAGRAM + 64];
    struct sockaddr_in from;
    int fromLen, n;
    const char *inf;
    DWORD start;

    snprintf(challenge, sizeof(challenge), "%08x", ht_random32());
    snprintf(text, sizeof(text), "getserversInfo %d %s", HTNET_PROTOCOL, challenge);
    for (i = 0; i < LOBBY_TRIES && got < 0; i++) {
        lobby_SendTextTo(s, server, text);
        start = GetTickCount();
        while ((int)(GetTickCount() - start) < LOBBY_RETRY_MS) {
            fd_set set;
            struct timeval wait = {0, 20000};

            FD_ZERO(&set);
            FD_SET(s, &set);
            if (select(0, &set, NULL, NULL, &wait) <= 0)
                continue;
            fromLen = sizeof(from);
            n = recvfrom(s, (char *)pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &fromLen);
            if (n <= 0 || !lobby_IsAddress(&from, server) || !ht_oob_parse(pkt, n, line, sizeof(line), &inf))
                continue;
            {
                char cmd[40], ch[40];

                if (sscanf(line, "%39s %39s %d %d", cmd, ch, &page, &last) != 4
                    || strcmp(cmd, "getserversInfoResponse") || strcmp(ch, challenge))
                    continue;
            }
            /* one infostring per line */
            snprintf(info, sizeof(info), "%s", inf);
            for (p = info; *p && !result; p = nl + 1) {
                nl = strchr(p, '\n');
                if (nl == NULL)
                    nl = p + strlen(p) - 1;
                else
                    *nl = 0;
                if (*p == '\\')
                    result = each(p, ctx);
            }
            if (last || result) {
                got = result;
                break;
            }
            start = GetTickCount();  /* more pages to come */
        }
    }
    return got < 0 ? -1 : got;
}

static int lobby_PrintOne(const char *info, void *ctx)
{
    char name[HTNET_LOBBY_LEN], id[16];

    (void)ctx;
    ht_info_get(info, "hostname", name, sizeof(name));
    ht_info_get(info, "lobby", id, sizeof(id));
    printf("  %-8s %-24s %d/%d%s%s%s\n", id, name, ht_info_get_int(info, "clients", 0),
           ht_info_get_int(info, "sv_maxclients", 0), ht_info_get_int(info, "g_needpass", 0) ? ", password" : "",
           ht_info_get_int(info, "delay", 1) > 1 ? ", input delay" : "",
           ht_info_get_int(info, "direct", 0) ? ", direct connections" : "");
    return 0;
}

static int lobby_MatchName(const char *info, void *ctx)
{
    char name[HTNET_LOBBY_LEN];

    ht_info_get(info, "hostname", name, sizeof(name));
    if (_stricmp(name, (const char *)ctx) != 0)
        return 0;
    return ht_info_get_int(info, "lobby", 0);
}

static SOCKET lobby_TempSocket(void)
{
    WSADATA wsa;
    struct sockaddr_in me;
    SOCKET s;

    WSAStartup(MAKEWORD(2, 2), &wsa);
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return s;
    memset(&me, 0, sizeof(me));
    me.sin_family = AF_INET;
    bind(s, (struct sockaddr *)&me, sizeof(me));
    return s;
}

/* --lobby-list: print the server's lobbies; the number of them, or -1 with no answer */
int __cdecl port_LobbyList(void)
{
    SOCKET s;
    int r;

    if (!s_haveServer) {
        fprintf(stderr, "port: lobby: --lobby-list needs --lobby-server\n");
        return -1;
    }
    s = lobby_TempSocket();
    if (s == INVALID_SOCKET)
        return -1;
    printf("port: lobby: lobbies on %s:%d\n", inet_ntoa(s_server.sin_addr), ntohs(s_server.sin_port));
    r = lobby_ForEach(s, &s_server, lobby_PrintOne, NULL);
    if (r < 0)
        printf("port: lobby: the server didn't answer\n");
    closesocket(s);
    WSACleanup();
    return r;
}

/* The LOBBY page's list of the lobby server's lobbies (the lobby-server setting). port_LobbyBrowse
   asks on a thread of its own, with a socket of its own (net_udp.c's may not be open, and the
   page mustn't wait up to 5 s for an answer); the page reads the state and the lobbies found. */
#define LOBBY_BROWSE_MAX 6   /* the page's room */
/* port_LobbyBrowseState: none asked, asking, the answer's in, no answer, the name doesn't resolve
   (pcmenu.cpp has the same) */
#define LOBBY_BROWSE_ASKING 1
#define LOBBY_BROWSE_DONE 2
#define LOBBY_BROWSE_SILENT 3
#define LOBBY_BROWSE_BAD 4

typedef struct LobbyFound {
    unsigned int id;
    char name[HTNET_LOBBY_LEN];
    int clients, max, password;
} LobbyFound;

typedef struct LobbyBrowse {
    LobbyFound found[LOBBY_BROWSE_MAX];
    int count, more;
} LobbyBrowse;

static SRWLOCK s_browseLock = SRWLOCK_INIT;
static LobbyBrowse s_browse;           /* the last answer, under s_browseLock */
static volatile LONG s_browseState;    /* LOBBY_BROWSE_* */

/* the lobby-server setting (settings_sdl.c), or --lobby-server's: resolved when it's used */
void __cdecl port_LobbySetServerName(const char *spec)
{
    snprintf(s_serverName, sizeof(s_serverName), "%s", spec ? spec : "");
    InterlockedExchange(&s_browseState, 0);
}

static int lobby_BrowseOne(const char *info, void *ctx)
{
    LobbyBrowse *b = (LobbyBrowse *)ctx;
    LobbyFound *f;
    char id[16];

    if (b->count >= LOBBY_BROWSE_MAX) {
        b->more++;
        return 0;
    }
    f = &b->found[b->count];
    ht_info_get(info, "lobby", id, sizeof(id));
    f->id = (unsigned int)strtoul(id, NULL, 10);
    if (f->id == 0)
        return 0;
    ht_info_get(info, "hostname", f->name, sizeof(f->name));
    f->clients = ht_info_get_int(info, "clients", 0);
    f->max = ht_info_get_int(info, "sv_maxclients", 0);
    f->password = ht_info_get_int(info, "g_needpass", 0);
    b->count++;
    return 0;
}

static DWORD WINAPI lobby_BrowseThread(LPVOID arg)
{
    struct sockaddr_in server;
    LobbyBrowse b;
    SOCKET s;
    int r = -1;

    memset(&b, 0, sizeof(b));
    if (!lobby_Resolve((const char *)arg, HTNET_MASTER_PORT, &server)) {
        free(arg);
        InterlockedExchange(&s_browseState, LOBBY_BROWSE_BAD);
        return 0;
    }
    free(arg);
    s = lobby_TempSocket();
    if (s != INVALID_SOCKET) {
        r = lobby_ForEach(s, &server, lobby_BrowseOne, &b);
        closesocket(s);
        WSACleanup();
    }
    AcquireSRWLockExclusive(&s_browseLock);
    s_browse = b;
    ReleaseSRWLockExclusive(&s_browseLock);
    printf("port: lobby: %s lists %d lobb%s\n", inet_ntoa(server.sin_addr), r < 0 ? 0 : b.count + b.more,
           b.count + b.more == 1 ? "y" : "ies");
    fflush(stdout);
    InterlockedExchange(&s_browseState, r < 0 ? LOBBY_BROWSE_SILENT : LOBBY_BROWSE_DONE);
    return 0;
}

/* ask the lobby server for its lobbies (nothing while asking already, or without a server) */
void __cdecl port_LobbyBrowse(void)
{
    char *spec;
    HANDLE t;

    if (!s_serverName[0] || s_browseState == LOBBY_BROWSE_ASKING)
        return;
    spec = _strdup(s_serverName);
    if (spec == NULL)
        return;
    InterlockedExchange(&s_browseState, LOBBY_BROWSE_ASKING);
    t = CreateThread(NULL, 0, lobby_BrowseThread, spec, 0, NULL);
    if (t == NULL) {
        free(spec);
        InterlockedExchange(&s_browseState, LOBBY_BROWSE_SILENT);
        return;
    }
    CloseHandle(t);
}

int __cdecl port_LobbyBrowseState(void)
{
    return (int)s_browseState;
}

/* lobby i of the last answer (its number, 0 past the end): name, members, size, whether it has a
   password; *more, if not NULL, the lobbies past the page's room */
unsigned int __cdecl port_LobbyBrowseGet(int i, char *name, int nameCap, int *clients, int *max, int *password,
                                         int *more)
{
    unsigned int id = 0;

    AcquireSRWLockShared(&s_browseLock);
    if (more != NULL)
        *more = s_browse.more;
    if (i >= 0 && i < s_browse.count) {
        const LobbyFound *f = &s_browse.found[i];

        id = f->id;
        snprintf(name, (size_t)nameCap, "%s", f->name);
        *clients = f->clients;
        *max = f->max;
        *password = f->password;
    }
    ReleaseSRWLockShared(&s_browseLock);
    return id;
}

/* The owner's REMOVE on the LOBBY page: unit (0-7) out of the lobby, through the server (the
   port's kick). 0 if this machine isn't the owner, the unit is its own or isn't there, or a removal
   is under way. */
int __cdecl port_LobbyRemove(int unit)
{
    if (!s_inLobby || s_kicked || s_removeWant || unit < 0 || unit >= SCALEFX_NET_UNITS || unit == s_unit
        || s_owner != s_unit || !(s_present & (1L << unit)))
        return 0;
    s_removeWantAt = GetTickCount();
    s_removeSentAt = s_removeWantAt - LOBBY_START_RESEND_MS;  /* the next lobby_Tick sends it */
    InterlockedExchange(&s_removeWant, unit + 1);
    printf("port: lobby: removing unit %d\n", unit + 1);
    fflush(stdout);
    return 1;
}

/* the unit (0-7) a REMOVE is under way for, or -1 */
int __cdecl port_LobbyRemoving(void)
{
    return (int)s_removeWant - 1;
}

/* the joined infostring (createResponse, joinResponse): this machine's lobby, unit and token */
static int lobby_Joined(const char *info, int *unit, char *why, size_t whyCap)
{
    char v[32];

    s_lobbyId = (unsigned int)ht_info_get_int(info, "lobby", 0);
    s_unit = ht_info_get_int(info, "unit", -1);
    ht_info_get(info, "token", v, sizeof(v));
    s_token = (unsigned int)strtoul(v, NULL, 16);
    if (s_unit < 0 || s_unit >= SCALEFX_NET_UNITS || s_token == 0) {
        snprintf(why, whyCap, "LOBBY UNIT %d IS MORE THAN THE PORT TAKES", s_unit + 1);
        return 0;
    }
    if (!s_lobbyDelayFixed)
        port_NetSetDelayAuto(ht_info_get_int(info, "delay", 1));
    printf("port: lobby: the lobby's input delay is at least %d frame%s\n", ht_info_get_int(info, "delay", 1),
           ht_info_get_int(info, "delay", 1) == 1 ? "" : "s");
    ht_info_get(info, "hostname", v, sizeof(v));
    snprintf(s_lobbyName, sizeof(s_lobbyName), "%s", v);
    if (!s_hosted) {
        if (!s_serverGiven) {
            int i;

            snprintf(s_address, sizeof(s_address), "%s", s_join);  /* the host, as given */
            for (i = 0; s_address[i]; i++)
                s_address[i] = (char)toupper((unsigned char)s_address[i]);
        } else {
            snprintf(s_address, sizeof(s_address), "%s:%d LOBBY %u", inet_ntoa(s_server.sin_addr),
                     ntohs(s_server.sin_port), s_lobbyId);
        }
    }
    printf("port: lobby: in lobby %u '%s' as unit %d\n", s_lobbyId, v, s_unit + 1);
    *unit = s_unit;
    s_inLobby = 1;
    lobby_Heard();
    s_kicked = 0;
    s_lastKeepalive = GetTickCount();
    s_membersVer = 0;
    InterlockedExchange(&s_startCount, -1);  /* the first "members" gives it: no start then */
    InterlockedExchange(&s_startWant, 0);
    InterlockedExchange(&s_startPending, 0);
    InterlockedExchange(&s_removeWant, 0);
    /* direct connections: the creator on a dedicated server chose them; a hosting game's client
       takes no part; a guest is asked (the LOBBY page), unless --lobby-direct answered */
    s_lobbyDirect = ht_info_get_int(info, "direct", 0) != 0;
    s_directSaid = 0;
    InterlockedExchange(&s_directTell, 0);
    if (!s_lobbyDirect)
        InterlockedExchange(&s_direct, LOBBY_DIRECT_NO);
    else if (s_hosted)
        InterlockedExchange(&s_direct, LOBBY_DIRECT_HOST);
    else if (s_create[0])
        InterlockedExchange(&s_direct, LOBBY_DIRECT_YES);
    else
        InterlockedExchange(&s_direct, s_directPreset == 1 ? LOBBY_DIRECT_YES
                                       : s_directPreset == 2 ? LOBBY_DIRECT_NO : LOBBY_DIRECT_ASK);
    if (s_direct == LOBBY_DIRECT_YES)
        InterlockedExchange(&s_directTell, 1);
    if (s_lobbyDirect)
        printf("port: lobby: the lobby allows direct connections: %s\n",
               s_direct == LOBBY_DIRECT_HOST ? "its guests may connect to each other"
               : s_direct == LOBBY_DIRECT_YES ? "accepted" : s_direct == LOBBY_DIRECT_NO ? "declined"
                                                                                       : "the player is asked");
    return 1;
}

/* Create or join the lobby the options name, on s (net_udp.c's socket, before its reading thread
   starts). The unit (0-7) goes in *unit. 0 on failure, with a reason for the player in why. */
int lobby_Open(SOCKET s, int *unit, unsigned int id, char *why, size_t whyCap)
{
    char text[600], info[HTNET_MAX_DATAGRAM + 1], line[HTNET_MAX_DATAGRAM + 1], nonce[16];
    char verifier[65] = "", word[40];
    unsigned int lobby;

    /* joining a host by its address: "the host" in what the player is told, not a lobby server */
    const char *server = !s_haveServer && s_join[0] ? "THE HOST" : "THE LOBBY SERVER";

    s_nonce = id;
    snprintf(nonce, sizeof(nonce), "%08x", ht_random32());
    if (s_hostName[0] && !lobby_HostStart(why, whyCap))
        return 0;
    if (!s_haveServer && s_join[0] && !lobby_Resolve(s_join, HTNET_LAN_PORT, &s_server)) {
        snprintf(why, whyCap, "NO HOST CALLED %s", s_join);
        return 0;
    }
    if (s_password[0]) {
        char salted[80];

        snprintf(salted, sizeof(salted), SCALEFX_LOBBY_SALT ":%s", s_password);
        sha256_hex2(salted, NULL, verifier);
    }
    if (s_create[0]) {
        info[0] = 0;
        ht_info_set(info, sizeof(info), "hostname", s_create);
        ht_info_set_int(info, sizeof(info), "sv_maxclients", s_size);
        ht_info_set_int(info, sizeof(info), "delay", s_lobbyDelay);
        ht_info_set(info, sizeof(info), "verifier", verifier);
        ht_info_set_int(info, sizeof(info), "protocol", HTNET_PROTOCOL);
        ht_info_set(info, sizeof(info), "name", s_player);
        if (s_connDirect)
            ht_info_set_int(info, sizeof(info), "direct", 1);  /* the port's server's (lobby.c) */
        snprintf(text, sizeof(text), "createLobby %s\n%s", nonce, info);
        if (!lobby_Request(s, text, "createResponse joinRejected", nonce, line, sizeof(line), info, sizeof(info))) {
            snprintf(why, whyCap, "THE LOBBY SERVER DIDN'T ANSWER");
            lobby_HostStop();
            return 0;
        }
    } else {
        /* a number is a lobby id, anything else a lobby's name */
        const char *p = s_join;

        while (isdigit((unsigned char)*p))
            p++;
        if (!s_haveServer) {
            lobby = 0;  /* a host's one lobby (docs/net_lobby.md, getinfo) */
            s_haveServer = 1;
        } else if (*p == 0) {
            lobby = (unsigned int)strtoul(s_join, NULL, 10);
        } else {
            /* a lobby being created at the same moment (a friend starting together) gets 5 s */
            DWORD start = GetTickCount();
            int r;

            while ((r = lobby_ForEach(s, &s_server, lobby_MatchName, s_join)) == 0 && GetTickCount() - start < 5000)
                Sleep(500);
            if (r <= 0) {
                snprintf(why, whyCap, r < 0 ? "THE LOBBY SERVER DIDN'T ANSWER" : "NO LOBBY CALLED %s", s_join);
                return 0;
            }
            lobby = (unsigned int)r;
        }
        snprintf(text, sizeof(text), "join %u %s", lobby, nonce);
        if (!lobby_Request(s, text, "challengeResponse joinRejected", nonce, line, sizeof(line), info,
                           sizeof(info))) {
            snprintf(why, whyCap, "%s DIDN'T ANSWER", server);
            return 0;
        }
        if (strncmp(line, "challengeResponse", 17) == 0) {
            char cmd[40], n2[40], salt[40], proof[65];

            if (sscanf(line, "%39s %39s %39s", cmd, n2, salt) != 3) {
                snprintf(why, whyCap, "%s SENT NO SALT", server);
                return 0;
            }
            sha256_hex2(salt, verifier, proof);
            info[0] = 0;
            ht_info_set(info, sizeof(info), "name", s_player);
            ht_info_set_int(info, sizeof(info), "protocol", HTNET_PROTOCOL);
            snprintf(text, sizeof(text), "join %u %s %s\n%s", lobby, nonce, proof, info);
            if (!lobby_Request(s, text, "joinResponse joinRejected", nonce, line, sizeof(line), info, sizeof(info))) {
                snprintf(why, whyCap, "%s DIDN'T ANSWER", server);
                return 0;
            }
        }
    }
    if (strncmp(line, "joinRejected", 12) == 0) {
        char cmd[40], n2[40];

        lobby_HostStop();
        word[0] = 0;
        sscanf(line, "%39s %39s %39s", cmd, n2, word);
        if (strcmp(word, "password") == 0)
            snprintf(why, whyCap, s_password[0] ? "WRONG PASSWORD" : "IT NEEDS A PASSWORD");
        else if (strcmp(word, "full") == 0)
            snprintf(why, whyCap, "THE GAME IS FULL");
        else if (strcmp(word, "banned") == 0)
            snprintf(why, whyCap, "YOU WERE REMOVED FROM THAT GAME");  /* the port's kick (lobby.c) */
        else
            snprintf(why, whyCap, "%s SAID NO: %s", s_hostName[0] || !s_haveServer ? "THE HOST" : "THE LOBBY", word);
        for (char *c = why; *c; c++)
            *c = (char)toupper((unsigned char)*c);
        return 0;
    }
    return lobby_Joined(info, unit, why, whyCap);
}

/* the relay's address, for net_udp.c to tell its packets from the rest */
int lobby_IsServer(const struct sockaddr_in *from)
{
    return s_inLobby && lobby_FromServer(from);
}

static void lobby_PrintMembers(const char *info)
{
    char key[8], name[HTNET_NAME_LEN], list[400] = "";
    int u;

    for (u = 0; u < HTNET_MAX_UNITS; u++) {
        snprintf(key, sizeof(key), "n%d", u);
        if (ht_info_get(info, key, name, sizeof(name))) {
            size_t len = strlen(list);

            snprintf(list + len, sizeof(list) - len, "%s%d %s", list[0] ? ", " : "", u + 1, name);
        }
    }
    printf("port: lobby: members: %s\n", list);
    fflush(stdout);
}

/* "A.B.C.D:PORT", as the server writes an address, into *to; 0 if it isn't one */
static int lobby_ParseAddr(const char *text, struct sockaddr_in *to)
{
    char ip[32];
    unsigned int port;

    if (sscanf(text, "%31[0-9.]:%u", ip, &port) != 2 || port == 0 || port > 65535)
        return 0;
    memset(to, 0, sizeof(*to));
    to->sin_family = AF_INET;
    to->sin_port = htons((unsigned short)port);
    return inet_pton(AF_INET, ip, &to->sin_addr) == 1;
}

/* The reading thread: a control message from the server (pkt, n bytes) */
void lobby_Control(SOCKET s, const unsigned char *pkt, int n)
{
    char line[HTNET_MAX_DATAGRAM + 1], cmd[40], name[HTNET_NAME_LEN], text[HTNET_CHAT_LEN];
    const char *info;
    unsigned int seq, ver;
    char tok[32];

    (void)s;
    if (!ht_oob_parse(pkt, n, line, sizeof(line), &info))
        return;
    cmd[0] = 0;
    sscanf(line, "%39s", cmd);
    lobby_Heard();
    if (!strcmp(cmd, "members")) {
        int u;

        LONG present = 0;

        s_membersVer = (unsigned int)ht_info_get_int(info, "ver", 0);
        InterlockedExchange(&s_owner, ht_info_get_int(info, "owner", -1));
        /* a name stays after its member has gone: a leaver leaves the lobby before the race
           drops it, and the player is told its name then */
        for (u = 0; u < HTNET_MAX_UNITS; u++) {
            char key[8], name[HTNET_NAME_LEN];

            snprintf(key, sizeof(key), "n%d", u);
            if (ht_info_get(info, key, name, sizeof(name)) && name[0]) {
                for (char *c = name; *c; c++)
                    *c = (char)toupper((unsigned char)*c);  /* the game's font */
                snprintf(s_names[u], sizeof(s_names[u]), "%s", name);
                present |= 1L << u;
            }
        }
        InterlockedExchange(&s_present, present);
        u = ht_info_get_int(info, "start", 0);
        if (s_startCount >= 0 && u > s_startCount) {
            s_startAt = GetTickCount();
            InterlockedExchange(&s_startPending, 1);
            printf("port: lobby: the owner starts a race (%d)\n", u);
        }
        InterlockedExchange(&s_startCount, u);
        if (s_startWant && u >= s_startWant)
            InterlockedExchange(&s_startWant, 0);  /* done */
        if (s_removeWant && !(present & (1L << (s_removeWant - 1)))) {
            printf("port: lobby: unit %ld removed\n", (long)s_removeWant);
            InterlockedExchange(&s_removeWant, 0);  /* done */
        }
        lobby_PrintMembers(info);
    } else if (!strcmp(cmd, "keepaliveAck")) {
        if (sscanf(line, "%*s %u %u", &seq, &ver) == 2 && ver != s_membersVer) {
            snprintf(tok, sizeof(tok), "getmembers %08x", s_token);
            lobby_SendText(s, tok);
        }
    } else if (!strcmp(cmd, "kicked")) {
        char why[16] = "";

        if (sscanf(line, "%*s %15s %15s", tok, why) >= 1 && strtoul(tok, NULL, 16) == s_token && !s_kicked) {
            /* the port's kick, and its drop for silence (lobby.c, cmake/deps.cmake) */
            s_kicked = strcmp(why, "removed") == 0 ? 2 : strcmp(why, "timeout") == 0 ? 3 : 1;
            printf("port: lobby: %s\n", s_kicked == 2 ? "the lobby's owner removed this machine"
                                       : s_kicked == 3 ? "the server dropped this machine: it heard nothing from it for 15 s"
                                                       : "the server no longer has this machine in the lobby");
            fflush(stdout);
        }
    } else if (!strcmp(cmd, "peers")) {
        /* the port's (lobby.c): the other members who agreed to direct connections, a<unit> at
           their addresses; only while this machine agrees */
        struct sockaddr_in addrs[SCALEFX_NET_UNITS];
        unsigned int mask = 0;
        int u;

        if (s_direct != LOBBY_DIRECT_YES)
            return;
        memset(addrs, 0, sizeof(addrs));
        for (u = 0; u < SCALEFX_NET_UNITS; u++) {
            char key[8], v[48];

            snprintf(key, sizeof(key), "a%d", u);
            if (u != s_unit && ht_info_get(info, key, v, sizeof(v)) && lobby_ParseAddr(v, &addrs[u]))
                mask |= 1u << u;
        }
        net_DirectSet(addrs, mask);
    } else if (!strcmp(cmd, "chat")) {
        ht_info_get(info, "name", name, sizeof(name));
        ht_info_get(info, "text", text, sizeof(text));
        printf("port: lobby: <%s> %s\n", name, text);
        fflush(stdout);
    }
}

/* The reading thread, every pass: the keepalive (docs/net_lobby.md: every 3 seconds) */
void lobby_Tick(SOCKET s)
{
    char text[160], info[64] = "";
    int rename;

    if (!s_inLobby || s_kicked)
        return;
    if (s_startWant && GetTickCount() - s_startSentAt >= LOBBY_START_RESEND_MS) {
        if (GetTickCount() - s_startWantAt > LOBBY_START_TRY_MS) {
            InterlockedExchange(&s_startWant, 0);
            printf("port: lobby: the server didn't take the race start\n");
        } else {
            s_startSentAt = GetTickCount();
            snprintf(text, sizeof(text), "startGame %08x %ld", s_token, (long)s_startWant);
            lobby_SendText(s, text);
        }
    }
    if (s_removeWant && GetTickCount() - s_removeSentAt >= LOBBY_START_RESEND_MS) {
        if (GetTickCount() - s_removeWantAt > LOBBY_START_TRY_MS) {
            InterlockedExchange(&s_removeWant, 0);
            printf("port: lobby: the server didn't remove the member\n");
        } else {
            s_removeSentAt = GetTickCount();
            snprintf(text, sizeof(text), "kick %08x %ld", s_token, (long)s_removeWant - 1);
            lobby_SendText(s, text);
        }
    }
    rename = InterlockedExchange(&s_renamePending, 0) != 0;
    if (s_lobbyDirect && (InterlockedExchange(&s_directTell, 0) || (s_directSaid && GetTickCount() - s_lastKeepalive >= HTNET_KEEPALIVE_MS))) {
        /* direct connections: this machine's answer (see the top); once yes was said, it goes with
           every keepalive, so that a lost one heals and the server's "peers" stays fresh */
        if (s_direct == LOBBY_DIRECT_YES || s_directSaid) {
            s_directSaid = 1;
            snprintf(text, sizeof(text), "direct %08x %d", s_token, s_direct == LOBBY_DIRECT_YES);
            lobby_SendText(s, text);
        }
    }
    if (!rename && GetTickCount() - s_lastKeepalive < HTNET_KEEPALIVE_MS)
        return;
    s_lastKeepalive = GetTickCount();
    if (rename)
        ht_info_set(info, sizeof(info), "name", s_player);  /* the server renames the member */
    snprintf(text, sizeof(text), "keepalive %08x %u%s%s", s_token, ++s_keepSeq, info[0] ? "\n" : "", info);
    lobby_SendText(s, text);
}

/* A game datagram (net_udp.c's header and message, len bytes) for the relay: the envelope, then
   the datagram, into out. dest: a lobby unit (0-7), or -1 for every other member. The length, or
   0 if it doesn't fit. */
int lobby_Wrap(unsigned char *out, int cap, const void *datagram, int len, int dest)
{
    HtEnvelope e;

    if (len > HTNET_MAX_PAYLOAD || (int)sizeof(e) + len > cap)
        return 0;
    memset(&e, 0, sizeof(e));
    e.magic = HTNET_MAGIC;
    e.version = HTNET_VERSION;
    e.unit = (unsigned char)s_unit;
    e.seq = ++s_envSeq;
    e.nonce = s_nonce;
    e.token = s_token;
    e.dest = dest < 0 ? HTNET_DEST_ALL : (unsigned char)dest;
    memcpy(out, &e, sizeof(e));
    memcpy(out + sizeof(e), datagram, len);
    return (int)sizeof(e) + len;
}

/* A datagram from the relay: the offset of what the envelope carries, or -1 if it isn't one */
int lobby_Unwrap(const unsigned char *pkt, int n)
{
    HtEnvelope e;

    if (n < (int)sizeof(e))
        return -1;
    memcpy(&e, pkt, sizeof(e));
    if (e.magic != HTNET_MAGIC || e.version != HTNET_VERSION)
        return -1;
    return (int)sizeof(e);
}

int lobby_Send(SOCKET s, const unsigned char *pkt, int n)
{
    return sendto(s, (const char *)pkt, n, 0, (const struct sockaddr *)&s_server, sizeof(s_server)) == n;
}

/* port_NetClose: leave the lobby (once; the server's 15-second timeout covers a lost one) */
void lobby_Leave(SOCKET s)
{
    char text[32];

    if (!s_inLobby)
        return;
    snprintf(text, sizeof(text), "leave %08x", s_token);
    lobby_SendText(s, text);
    s_inLobby = 0;
    if (s_hosted != NULL) {
        Sleep(50);  /* the hosted server takes the leave before it closes */
        lobby_HostStop();
    }
}
