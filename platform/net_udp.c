/* net_udp.c - the port's UDP transport under the cabinet link (DECOMP_PLAN.md, Phase 11).
 *
 * The arcade's link (docs/arcade.md, "Network link") sends net_link's structs bare, by UDP
 * broadcast on fixed 192.168.200.x addresses. The port keeps net_link's messages and rules as they
 * are (src/net_link.c, src/statemgr.c), and replaces only the driver under net_comm
 * (port_hydro/glue/net_comm_port.c) with this, its own protocol:
 *
 *  - Unit N (1-8) listens on UDP port base + N - 1 (base 27530 by default, --net-port), so two
 *    copies on one PC can link too. The unit is the player's choice (--net-unit N) or found at
 *    start-up (--net: port_NetOpen's probe, below).
 *  - Every datagram starts with a header (NetHeader): a magic, the protocol version, the sender's
 *    unit and id, a sequence number, who it's for (0 for everyone), its kind (a message of the
 *    game's, or the probe's NK_PROBE and NK_TAKEN) and the size of what follows.
 *  - Recent messages ride along (protocol 4, 2026-12-02): a message to the group or to one unit
 *    goes out with the last NET_BUNDLE sent the same way in the past NET_BUNDLE_AGE ms in front of
 *    it, each with its own header, as long as the datagram stays within NET_DATAGRAM_MAX (the
 *    lobby relay's limit). In a race that's the last frames' controls, so one lost datagram costs
 *    a frame, not net_link's resend 12 ticks later. Receivers keep the first copy of each by its
 *    sequence number, as they did for the LAN's duplicate copies.
 *  - Quick resend (2026-12-02): the last such datagram is kept as it went out, and when nothing new
 *    has followed it for s_resendMs (40 ms by default, more than a frame), the reading thread sends
 *    it again, every s_resendMs until it is NET_RESEND_FOR ms old. In a running race a new one
 *    goes out every frame, so this only happens while the race waits: then everyone's last
 *    controls go out again within 40 ms, where net_link resends only after 12 ticks (200 ms).
 *  - Round trips (2026-12-02): every NET_PING_MS the reading thread sends NK_PING (its clock, in
 *    microseconds) to every peer heard from (through the relay: to every member), and answers each
 *    NK_PING with NK_PONG carrying the clock back. Each peer keeps its last NET_RTT_KEEP round
 *    trips; port_NetSuggestDelay turns the worst of them, over the peers heard from lately, into
 *    the input delay that covers it (src/net_link.c asks for it with its seed). A peer's worst is
 *    its second-worst, so that one late answer doesn't count.
 *  - A machine's "address", as net_link sees it, is a random number drawn at start-up, not its
 *    IP: net_link drops messages that carry its own address, and two copies on one PC share an IP.
 *  - "Everyone" means the unit ports at the LAN broadcast address and on this PC (127.0.0.1),
 *    every peer given with --net-peer, and every peer heard from; a peer that gets more than one
 *    copy drops the rest by sequence number. The unit ports are all eight, less each one whose
 *    unit was heard from in the last 3 seconds: that machine gets its copy at the address it was
 *    heard from.
 *  - "The group" (net_comm's local multicast: a race's controls, seed and ready messages) means
 *    every peer heard from, each at its address, and no broadcast: a unit joins a group only
 *    through messages of its own, so every member is a peer already. So in a race each message
 *    goes once to each other unit, where broadcasting it would make 16 datagrams a message, 30
 *    times a second from each unit.
 *  - "One unit" goes to the address it was last heard from, or to everyone with the header naming
 *    it if it hasn't been heard from yet.
 *  - A thread of its own reads the socket: it answers probes at once (a unit loading a track runs
 *    no frames for seconds) and queues the game's messages for net_comm_ProcessMsgsInBufferPool.
 *
 * Finding a unit number (--net). Each candidate is tried in turn, the last one this machine had
 * first (net-last-unit in port_hydro.cfg), then 1 to 8:
 *  1. Bind its port. A copy on this PC that has it already makes that fail at once.
 *  2. Send NK_PROBE for it to everyone four times over 0.4 seconds, and listen half a second. A
 *     unit running with that number answers NK_TAKEN (from its thread), and any message of the
 *     game's from that number counts too. A machine probing the same number at the same time
 *     answers with its own probes: the lower id keeps the number, and the other goes on.
 *  3. No answer: the number is this machine's.
 * If two machines still end up with one number (a split network), the first message from the
 * other tells this one (port_NetDuplicate), and net_comm_port.c raises the link's "conflicting
 * id" error.
 *
 * Not the arcade's protocol: a real cabinet would ignore these datagrams (they're on other
 * ports), and racing one needs the arcade's own (DECOMP_PLAN.md, Phase 11's stretch goal).
 *
 * Internet lobbies (--lobby-server with --lobby-create or --lobby-join; net_lobby.c,
 * docs/net_lobby.md). The socket binds any free port, and the lobby gives the unit: no probe.
 * Every datagram, header and all, goes to the lobby's relay inside its envelope, once: to the
 * unit of the machine it's for, or to every other member. The relay's copies come back the same
 * way, and are read as if they had come straight from the sender. The server's control messages
 * go to net_lobby.c, and this thread sends its keepalives.
 *
 * Direct connections (DECOMP_PLAN.md Phase 11 item 7; docs/port.md, "Direct connections"). In a
 * lobby whose creator allows them, each member who agrees is given the others who agreed, by unit,
 * at their addresses as the server sees them (the server's "peers", net_lobby.c: net_DirectSet).
 * The reading thread then punches through to each: NK_PUNCH to its address every NET_PUNCH_MS,
 * which the other answers straight back with NK_PUNCHED. An answer proves the way open in both
 * directions (each one's router has seen the other's packets go out), and while answers keep
 * coming, datagrams for that unit go to it straight, raw as on the LAN, and not through the relay
 * (net_RelayOut). The punches go on every NET_PUNCH_KEEP_MS, to keep the routers' mappings open and
 * to notice a way that closes: once the last answer is NET_DIRECT_SURE old, datagrams for the unit
 * go both ways (it keeps the first copy), and after NET_DIRECT_LIVE without one the pair is back
 * on the relay. Never a gap: net_link drops a unit it hasn't heard from for 1.55 s
 * (net_link_PreWorkReceive), and a pair whose datagrams stopped one way only would drop each other
 * unevenly, which splits the race (seen with a 2 s wait, 2026-12-05). Only the
 * relay's datagrams and those from a given address, carrying that address's unit, are read. A pair
 * whose routers never let a punch through stays relayed, and a member who declined is never given
 * nor punched: lockstep doesn't care which way each pair's datagrams go.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

#define NET_MAGIC 0x4C4E5448u      /* "HTNL" */
#include "scalefx_game.h"
#include "port_net.h"
#include "net_lobby.h"

#define NET_PROTOCOL 5             /* 5: the input delay's messages (net_link.c: NetControlsMsg's
                                      hist, NetSeedMsg's portDelay) and NK_PING; 4: several messages
                                      a datagram; 3: up to eight units (2 had four, and indexed past
                                      them) */
#define NET_MAX_PEERS 16
#define NET_MAX_GIVEN 8
#define NET_MAX_PAYLOAD 0x200      /* net_comm's buffers */
#define NET_QUEUE 128              /* messages read and not yet taken by the game */
#define NET_PEER_LIVE 3000         /* ms: a unit heard from this recently gets its copies direct */
#define NET_BUNDLE 2               /* earlier messages that ride along with a new one */
#define NET_BUNDLE_AGE 250         /* ms: no older than this */
#define NET_DATAGRAM_MAX 0x200     /* a datagram with messages riding along stays within this */
#define NET_RESEND_FOR 600         /* ms: the quick resend gives up on a datagram this old */

/* NetHeader.kind */
#define NK_GAME 0
#define NK_PROBE 1                 /* is unit `unit` taken? (from a machine finding its number) */
#define NK_TAKEN 2                 /* unit `unit` is taken: the answer */
#define NK_PING 3                  /* a round trip: 4 bytes, the sender's clock (microseconds) */
#define NK_PONG 4                  /* the answer to NK_PING, to its sender: the clock it carried */
#define NK_PUNCH 5                 /* direct connections: is the way to `to` open? 4 bytes, a clock */
#define NK_PUNCHED 6               /* the answer to NK_PUNCH, straight back: the clock it carried */

#define NET_PUNCH_MS 200           /* direct connections: punches while the way isn't open, */
#define NET_PUNCH_SLOW_MS 2000     /*   after NET_PUNCH_TRY ms without an answer, */
#define NET_PUNCH_TRY 10000
#define NET_PUNCH_KEEP_MS 200      /*   and while it is */
#define NET_DIRECT_SURE 450        /* ms: a pair is direct only while a punch was answered this
                                      recently; after it, through the relay as well, */
#define NET_DIRECT_LIVE 1500       /*   and after this, through the relay only */

#define NET_PING_MS 500
#define NET_RTT_KEEP 8             /* round trips kept per peer: the last 4 seconds */
#define NET_FRAME_US 33333         /* a race frame (30 a second) */

typedef struct NetHeader {
    unsigned int magic;
    unsigned short protocol;
    unsigned short unit;           /* the sender's unit, 0-7; NK_PROBE/NK_TAKEN: the one asked about */
    unsigned int from;             /* the sender's id */
    unsigned int seq;
    unsigned int to;               /* 0 for everyone */
    unsigned short kind;           /* NK_* */
    unsigned short size;           /* the message's bytes after this header */
} NetHeader;

typedef struct NetPeer {
    unsigned int id;
    unsigned int unit;             /* its unit, 0-7, as its last message said */
    struct sockaddr_in addr;
    unsigned int lastSeq;          /* the highest sequence number taken */
    unsigned long long seen;       /* bit n: lastSeq - n taken */
    unsigned int heardAt;          /* GetTickCount */
    unsigned int rtt[NET_RTT_KEEP];  /* microseconds, 0 none */
    int rttNext;
    unsigned int rttAt;            /* GetTickCount of the last */
} NetPeer;

typedef struct NetQueued {
    int len;
    char data[NET_MAX_PAYLOAD];
} NetQueued;

/* the last datagram sent to the group or to one unit, as it went out, for the quick resend */
#define NET_RELAY_NONE (-2)
typedef struct NetLast {
    int used;
    DWORD at;                      /* when net_Send sent it */
    DWORD resentAt;                /* when it last went out */
    int relayDest;                 /* also through the lobby's relay, wrapped for it: a unit, -1 every
                                      other member; NET_RELAY_NONE not */
    int len;
    char data[sizeof(NetHeader) + NET_MAX_PAYLOAD + NET_DATAGRAM_MAX];  /* as sent straight */
    int n;                         /* the addresses it went to straight */
    struct sockaddr_in addrs[NET_MAX_PEERS];
} NetLast;

/* a member this one connects to directly (see the top), by unit; under s_lock */
typedef struct NetDirect {
    int known;                     /* the server gave its address */
    struct sockaddr_in addr;
    DWORD since;                   /* GetTickCount when it was given */
    DWORD punchAt;                 /* the last NK_PUNCH sent */
    DWORD okAt;                    /* the last NK_PUNCHED from it; 0 none yet */
    int state;                     /* 0 trying, 1 direct, 2 was direct and stopped answering */
} NetDirect;

/* a message sent to the group or to one unit, kept to ride along with the next ones */
typedef struct NetSent {
    unsigned int to;               /* as net_Send's */
    int peers;
    DWORD at;                      /* GetTickCount */
    int len;                       /* header and message */
    char data[sizeof(NetHeader) + NET_MAX_PAYLOAD];
} NetSent;

static SOCKET s_sock = INVALID_SOCKET;
static int s_unit;
static int s_base = SCALEFX_NET_PORT;  /* the game's (scalefx_game.h), or --net-port */
static unsigned long s_bindAddr = INADDR_ANY;  /* --net-bind, network order */
static unsigned int s_id;
static unsigned int s_seq;
static NetPeer s_peers[NET_MAX_PEERS];
static struct sockaddr_in s_given[NET_MAX_GIVEN];  /* --net-peer, port 0: every unit port */
static int s_numGiven;
static unsigned int s_sent, s_received, s_dropped;
static FILE *s_log;
static char s_failReason[96];

/* the reading thread and what it hands over */
static HANDLE s_thread;
static volatile LONG s_running;
static CRITICAL_SECTION s_lock;    /* s_peers, s_queue */
static int s_lockReady;
static NetQueued s_queue[NET_QUEUE];
static int s_queueHead, s_queueCount;
static volatile unsigned int s_duplicate;  /* the id of another machine with this unit, 0 none */
static int s_relay;                /* in an internet lobby: everything goes through its relay */
static NetSent s_history[NET_BUNDLE];
static int s_historyNext;
static int s_bundle = NET_BUNDLE;  /* --net-bundle 0-2 (testing) */
static unsigned int s_loss;        /* --net-loss PCT (testing): datagrams dropped on the way out */
static unsigned int s_lossState = 0x12345678u;
static NetLast s_last;             /* under s_lock */
static int s_resendMs = 40;        /* --net-resend MS (0: off) */
static unsigned int s_resent;
static NetDirect s_direct[SCALEFX_NET_UNITS];  /* under s_lock */
static unsigned int s_sentDirect, s_sentRelayed;  /* datagrams, for the log */
static int s_punchFail = -1;       /* --net-punch-fail SECS (testing); -1 off */
static DWORD s_openAt;             /* GetTickCount at port_NetOpen */

/* --net-punch-fail SECS (testing): from SECS seconds after the link opens, read nothing but the
   relay's datagrams, so that no punch is answered: with 0 every pair stays on the relay, as behind
   routers that don't let one through; later, a direct connection that closes mid-race */
void __cdecl port_NetSetPunchFail(int secs)
{
    s_punchFail = secs;
}

/* --net-port */
void __cdecl port_NetSetBasePort(int port)
{
    s_base = port;
}

/* --net-resend MS: the quick resend's interval (0: off), see the top */
void __cdecl port_NetSetResend(int ms)
{
    s_resendMs = ms < 0 ? 0 : ms;
}

/* --net-bundle N (testing): how many earlier messages ride along, 0 to NET_BUNDLE */
void __cdecl port_NetSetBundle(int n)
{
    s_bundle = n < 0 ? 0 : n > NET_BUNDLE ? NET_BUNDLE : n;
}

/* --net-loss PCT (testing): drop that share of the datagrams this machine sends, as a lossy
   network would */
void __cdecl port_NetSetLoss(int pct)
{
    s_loss = pct < 0 ? 0 : pct > 100 ? 100 : (unsigned int)pct;
}

/* --net-lose TYPE:N (testing): the first N game messages of net_link type TYPE this machine
   sends are lost, every copy of the datagram that first carries each one (a copy riding along
   later, or the quick resend's, still goes: --net-bundle 0 --net-resend 0 for the original's
   link) */
static unsigned int s_loseType, s_loseCount;
static _Thread_local int s_loseNow;  /* net_Send's datagram is one of them */

void __cdecl port_NetSetLose(int type, int count)
{
    s_loseType = (unsigned int)type;
    s_loseCount = count < 0 ? 0 : (unsigned int)count;
}

/* 1 if --net-loss drops the next datagram */
static int net_Lost(void)
{
    if (s_loseNow)
        return 1;
    if (s_loss == 0)
        return 0;
    s_lossState ^= s_lossState << 13;
    s_lossState ^= s_lossState >> 17;
    s_lossState ^= s_lossState << 5;
    return s_lossState % 100 < s_loss;
}

/* --net-log */
void __cdecl port_NetSetLog(const char *path)
{
    s_log = fopen(path, "w");
}

static int net_Startup(void)
{
    WSADATA wsa;

    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
}

/* --net-peer HOST[:PORT]; 0 if HOST doesn't resolve */
int __cdecl port_NetAddPeer(const char *spec)
{
    char host[256];
    const char *colon = strrchr(spec, ':');
    struct addrinfo hints, *res;
    int port = 0;
    size_t n = colon ? (size_t)(colon - spec) : strlen(spec);

    if (s_numGiven >= NET_MAX_GIVEN || n == 0 || n >= sizeof(host))
        return 0;
    memcpy(host, spec, n);
    host[n] = 0;
    if (colon)
        port = atoi(colon + 1);
    net_Startup();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0)
        return 0;
    s_given[s_numGiven] = *(struct sockaddr_in *)res->ai_addr;
    s_given[s_numGiven].sin_port = htons((unsigned short)port);
    s_numGiven++;
    freeaddrinfo(res);
    return 1;
}

/* --net-bind ADDR: listen on this local address only (a machine with several networks; or, with
   127.0.0.x, copies on one PC that act as separate machines, each able to own every unit port) */
int __cdecl port_NetSetBind(const char *addr)
{
    struct in_addr a;

    net_Startup();
    if (inet_pton(AF_INET, addr, &a) != 1)
        return 0;
    s_bindAddr = a.s_addr;
    return 1;
}

/* why port_NetOpen failed, for the player */
const char *__cdecl port_NetFailReason(void)
{
    return s_failReason;
}

static void net_Log(const char *fmt, ...)
{
    va_list ap;

    if (s_log == NULL)
        return;
    fprintf(s_log, "%10lu ", GetTickCount());
    va_start(ap, fmt);
    vfprintf(s_log, fmt, ap);
    va_end(ap);
    fputc('\n', s_log);
    fflush(s_log);
}

/* a socket on UDP port `port` (0: any free one), or INVALID_SOCKET if it's in use */
static SOCKET net_BindPort(int port)
{
    struct sockaddr_in me;
    u_long nonblocking = 1;
    BOOL on = TRUE, off = FALSE;
    DWORD bytes;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    if (s == INVALID_SOCKET)
        return s;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));
    ioctlsocket(s, FIONBIO, &nonblocking);
    /* no WSAECONNRESET from recvfrom after a copy went to a unit port nobody listens on */
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), NULL, 0, &bytes, NULL, NULL);
    memset(&me, 0, sizeof(me));
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = s_bindAddr;
    me.sin_port = htons((unsigned short)port);
    if (bind(s, (struct sockaddr *)&me, sizeof(me)) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

/* a socket on unit's port, or INVALID_SOCKET if this PC has it already */
static SOCKET net_Bind(int unit)
{
    return net_BindPort(s_base + unit);
}

static void net_SendTo(SOCKET s, const char *buf, int len, const struct sockaddr_in *to)
{
    if (net_Lost())
        return;
    sendto(s, buf, len, 0, (const struct sockaddr *)to, sizeof(*to));
}

/* to the unit ports at ip, but those in skip (bit n: unit n's) */
static void net_SendToPorts(SOCKET s, const char *buf, int len, unsigned long ip, unsigned int skip)
{
    struct sockaddr_in to;
    int u;

    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = ip;
    for (u = 0; u < SCALEFX_NET_UNITS; u++) {
        if (skip & 1u << u)
            continue;
        to.sin_port = htons((unsigned short)(s_base + u));
        net_SendTo(s, buf, len, &to);
    }
}

/* to the unit ports at the broadcast address, on this PC and at every --net-peer, but those in
   skip (units heard from lately, which the caller sends to directly) */
static void net_SendToEveryone(SOCKET s, const char *buf, int len, unsigned int skip)
{
    int i;

    net_SendToPorts(s, buf, len, htonl(INADDR_BROADCAST), skip);
    net_SendToPorts(s, buf, len, htonl(INADDR_LOOPBACK), skip);
    for (i = 0; i < s_numGiven; i++) {
        if (s_given[i].sin_port != 0)
            net_SendTo(s, buf, len, &s_given[i]);
        else
            net_SendToPorts(s, buf, len, s_given[i].sin_addr.s_addr, skip);
    }
}

static void net_Header(NetHeader *h, unsigned int kind, int unit, unsigned int seq, unsigned int to, int size)
{
    h->magic = NET_MAGIC;
    h->protocol = NET_PROTOCOL;
    h->unit = (unsigned short)unit;
    h->from = s_id;
    h->seq = seq;
    h->to = to;
    h->kind = (unsigned short)kind;
    h->size = (unsigned short)size;
}

static int net_Valid(const NetHeader *h, int len)
{
    return len >= (int)sizeof(NetHeader) && h->magic == NET_MAGIC && h->protocol == NET_PROTOCOL
           && h->from != s_id;
}

/* Probe for unit on s (bound to its port): 1 if nobody else has it */
static int net_Probe(SOCKET s, int unit)
{
    NetHeader probe, taken;
    char buf[sizeof(NetHeader) + NET_MAX_PAYLOAD + 64];
    NetHeader *h = (NetHeader *)buf;
    struct sockaddr_in from;
    int fromLen, len, sent = 0;
    DWORD start = GetTickCount(), now;

    net_Header(&probe, NK_PROBE, unit, 0, 0, 0);
    net_Header(&taken, NK_TAKEN, unit, 0, 0, 0);
    for (;;) {
        now = GetTickCount() - start;
        if (sent < 4 && now >= (DWORD)sent * 100) {
            net_SendToEveryone(s, (const char *)&probe, sizeof(probe), 0);
            sent++;
        }
        if (now >= 500)
            return 1;
        fromLen = sizeof(from);
        len = recvfrom(s, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fromLen);
        if (len < 0) {
            Sleep(2);
            continue;
        }
        if (!net_Valid(h, len) || h->unit != unit)
            continue;
        switch (h->kind) {
        case NK_TAKEN:
            net_Log("probe unit %d: taken by %08X", unit + 1, h->from);
            return 0;
        case NK_GAME:
            net_Log("probe unit %d: %08X is racing with it", unit + 1, h->from);
            return 0;
        case NK_PROBE:
            if (h->from < s_id) {
                net_Log("probe unit %d: %08X wants it too and keeps it", unit + 1, h->from);
                return 0;
            }
            net_SendTo(s, (const char *)&taken, sizeof(taken), &from);  /* ours: the lower id */
            break;
        }
    }
}

static NetPeer *net_FindPeer(unsigned int id)
{
    int i;

    for (i = 0; i < NET_MAX_PEERS; i++) {
        if (s_peers[i].id == id)
            return &s_peers[i];
    }
    return NULL;
}

/* 1 if seq from p hasn't been taken yet (and mark it taken) */
static int net_FirstCopy(NetPeer *p, unsigned int seq)
{
    unsigned int back;

    if (seq > p->lastSeq) {
        unsigned int ahead = seq - p->lastSeq;
        p->seen = ahead >= 64 ? 0 : p->seen << ahead;
        p->seen |= 1;
        p->lastSeq = seq;
        return 1;
    }
    back = p->lastSeq - seq;
    if (back >= 64 || (p->seen & (1ull << back)))
        return 0;
    p->seen |= 1ull << back;
    return 1;
}

/* a clock in microseconds, for round trips */
static unsigned int net_NowUs(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;

    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (unsigned int)(now.QuadPart * 1000000 / freq.QuadPart);
}

/* another version of the port's link protocol seen on the network (the reading thread sets it),
   for the main thread to tell the player (win_sdl.c); 0 none */
static volatile unsigned int s_otherVersion;

unsigned int __cdecl port_NetOtherVersion(void)
{
    return s_otherVersion;
}

/* the same clock for src/net_link.c (microseconds) */
unsigned int __cdecl port_NetNowUs(void)
{
    return net_NowUs();
}

/* ---- direct connections (see the top) ---- */

/* 1 while datagrams for unit go to it straight (s_lock held) */
static int net_DirectOk(int u, DWORD now)
{
    return s_direct[u].known && s_direct[u].okAt != 0 && now - s_direct[u].okAt < NET_DIRECT_LIVE;
}

/* net_lobby.c, from the server's "peers" (the reading thread), or with mask 0 when this machine
   takes its agreement back (the main thread): the members to connect to directly. A member given
   again at the same address keeps its state; one at a new address starts over; one left out goes
   back to the relay. */
void net_DirectSet(const struct sockaddr_in *addrs, unsigned int mask)
{
    char said[SCALEFX_NET_UNITS][96];
    DWORD now = GetTickCount();
    int u;

    if (!s_lockReady)
        return;
    EnterCriticalSection(&s_lock);
    for (u = 0; u < SCALEFX_NET_UNITS; u++) {
        NetDirect *d = &s_direct[u];

        said[u][0] = 0;
        if ((mask & 1u << u) && u != s_unit) {
            if (d->known && d->addr.sin_addr.s_addr == addrs[u].sin_addr.s_addr && d->addr.sin_port == addrs[u].sin_port)
                continue;
            memset(d, 0, sizeof(*d));
            d->known = 1;
            d->addr = addrs[u];
            d->since = now;
            d->punchAt = now - NET_PUNCH_MS;  /* at once */
            snprintf(said[u], sizeof(said[u]), "unit %d: trying a direct connection to %s:%d", u + 1,
                     inet_ntoa(addrs[u].sin_addr), ntohs(addrs[u].sin_port));
        } else if (d->known) {
            memset(d, 0, sizeof(*d));
            snprintf(said[u], sizeof(said[u]), "unit %d: no direct connection: through the relay", u + 1);
        }
    }
    LeaveCriticalSection(&s_lock);
    for (u = 0; u < SCALEFX_NET_UNITS; u++) {
        if (said[u][0]) {
            printf("port: net: %s\n", said[u]);
            net_Log("%s", said[u]);
        }
    }
    fflush(stdout);
}

/* the unit whose given address from is, or -1 */
static int net_DirectFrom(const struct sockaddr_in *from)
{
    int u, found = -1;

    EnterCriticalSection(&s_lock);
    for (u = 0; u < SCALEFX_NET_UNITS && found < 0; u++) {
        if (s_direct[u].known && s_direct[u].addr.sin_addr.s_addr == from->sin_addr.s_addr
            && s_direct[u].addr.sin_port == from->sin_port)
            found = u;
    }
    LeaveCriticalSection(&s_lock);
    return found;
}

/* The lobby page (pcmenu.cpp): how datagrams for unit go: 0 through the relay (or not in a lobby),
   1 straight to it, 2 trying to connect directly */
int __cdecl port_NetDirectRoute(int unit)
{
    int r = 0;

    if (s_sock == INVALID_SOCKET || !s_lockReady || !s_relay || unit < 0 || unit >= SCALEFX_NET_UNITS)
        return 0;
    EnterCriticalSection(&s_lock);
    if (s_direct[unit].known)
        r = net_DirectOk(unit, GetTickCount()) ? 1 : 2;
    LeaveCriticalSection(&s_lock);
    return r;
}

/* The reading thread, every pass: NK_PUNCH to each member given, as often as its state asks;
   a pair that stopped answering is said to be back on the relay */
static void net_Punch(void)
{
    char buf[sizeof(NetHeader) + 4];
    struct sockaddr_in to[SCALEFX_NET_UNITS];
    int lost[SCALEFX_NET_UNITS];
    unsigned int stamp = net_NowUs();
    DWORD now = GetTickCount(), every;
    int u, n = 0, nlost = 0;

    net_Header((NetHeader *)buf, NK_PUNCH, s_unit, 0, 0, 4);
    memcpy(buf + sizeof(NetHeader), &stamp, 4);
    EnterCriticalSection(&s_lock);
    for (u = 0; u < SCALEFX_NET_UNITS; u++) {
        NetDirect *d = &s_direct[u];
        int ok;

        if (!d->known)
            continue;
        ok = net_DirectOk(u, now);
        if (d->state == 1 && !ok) {
            d->state = 2;
            d->since = now;  /* trying again: quickly at first */
            lost[nlost++] = u;
        }
        every = ok ? NET_PUNCH_KEEP_MS : now - d->since < NET_PUNCH_TRY ? NET_PUNCH_MS : NET_PUNCH_SLOW_MS;
        if (now - d->punchAt < every)
            continue;
        d->punchAt = now;
        to[n++] = d->addr;
    }
    LeaveCriticalSection(&s_lock);
    for (u = 0; u < n; u++)
        net_SendTo(s_sock, buf, sizeof(buf), &to[u]);
    for (u = 0; u < nlost; u++) {
        printf("port: net: unit %d: the direct connection stopped answering: through the relay\n", lost[u] + 1);
        net_Log("unit %d: direct connection lost", lost[u] + 1);
    }
    if (nlost)
        fflush(stdout);
}

/* The reading thread: an NK_PUNCH or NK_PUNCHED from unit (by the address it came from, its
   given one; never through the relay) */
static void net_PunchIn(const NetHeader *h, const char *payload, const struct sockaddr_in *from, int unit)
{
    char buf[sizeof(NetHeader) + 4];
    unsigned int stamp;
    int first = 0;

    if (unit < 0 || h->size < 4)
        return;
    memcpy(&stamp, payload, 4);
    if (h->kind == NK_PUNCH) {
        net_Header((NetHeader *)buf, NK_PUNCHED, s_unit, 0, h->from, 4);
        memcpy(buf + sizeof(NetHeader), &stamp, 4);
        net_SendTo(s_sock, buf, sizeof(buf), from);
        return;
    }
    if (h->to != s_id)
        return;
    EnterCriticalSection(&s_lock);
    if (s_direct[unit].known) {
        s_direct[unit].okAt = GetTickCount();
        if (s_direct[unit].okAt == 0)
            s_direct[unit].okAt = 1;
        first = s_direct[unit].state != 1;
        s_direct[unit].state = 1;
    }
    LeaveCriticalSection(&s_lock);
    if (first) {
        printf("port: net: unit %d: direct (a round trip of %u ms)\n", unit + 1, (net_NowUs() - stamp + 500) / 1000);
        fflush(stdout);
        net_Log("unit %d: direct", unit + 1);
    }
}

static void net_KeepLast(int relayDest, const char *data, int len, const struct sockaddr_in *addrs, int n, DWORD now);

/* In a lobby: a datagram (buf, len, unwrapped) for unit dest (0-7), or every other member (-1),
   straight to each such member while its direct connection is open, through the relay to the
   rest. keep: it's for the quick resend. 1 if it went out. */
static int net_RelayOut(const char *buf, int len, int dest, int keep, DWORD now)
{
    unsigned char wrapped[sizeof(NetHeader) + NET_MAX_PAYLOAD + NET_DATAGRAM_MAX + 64];
    struct sockaddr_in addrs[SCALEFX_NET_UNITS];
    unsigned int direct = 0, need;
    int n = 0, u, relayDest, wlen, ok = 1;

    EnterCriticalSection(&s_lock);
    for (u = 0; u < SCALEFX_NET_UNITS; u++) {
        if ((dest < 0 || dest == u) && net_DirectOk(u, now)) {
            addrs[n++] = s_direct[u].addr;
            if (now - s_direct[u].okAt < NET_DIRECT_SURE)
                direct |= 1u << u;  /* straight only; otherwise through the relay as well */
        }
    }
    LeaveCriticalSection(&s_lock);
    if (dest >= 0) {
        relayDest = direct ? NET_RELAY_NONE : dest;  /* (if n: straight as well) */
    } else if (!direct || (need = lobby_Others() & ~(1u << s_unit)) == 0) {
        relayDest = -1;  /* everyone through the relay (or the members aren't known yet) */
    } else {
        /* the members not reached straight: none, one (to it), or more (to all: the ones reached
           straight drop the relay's copy as a duplicate) */
        need &= ~direct;
        relayDest = need == 0 ? NET_RELAY_NONE : -1;
        if (need != 0 && (need & (need - 1)) == 0) {
            for (u = 0; !(need & 1u << u); u++)
                ;
            relayDest = u;
        }
    }
    if (keep)
        net_KeepLast(relayDest, buf, len, addrs, n, now);
    for (u = 0; u < n; u++) {
        net_SendTo(s_sock, buf, len, &addrs[u]);
        s_sentDirect++;
    }
    if (relayDest != NET_RELAY_NONE) {
        wlen = lobby_Wrap(wrapped, sizeof(wrapped), buf, len, relayDest);
        ok = wlen > 0 && (net_Lost() || lobby_Send(s_sock, wrapped, wlen));
        s_sentRelayed++;
    }
    return ok;
}

/* The reading thread, every NET_PING_MS: NK_PING to every peer heard from (see the top) */
static void net_Ping(void)
{
    static DWORD last;
    char buf[sizeof(NetHeader) + 4];
    NetHeader *h = (NetHeader *)buf;
    struct sockaddr_in addrs[NET_MAX_PEERS];
    unsigned int stamp = net_NowUs();
    DWORD now = GetTickCount();
    int i, n = 0;

    if (now - last < NET_PING_MS)
        return;
    last = now;
    net_Header(h, NK_PING, s_unit, 0, 0, 4);
    memcpy(buf + sizeof(NetHeader), &stamp, 4);
    if (s_relay) {
        net_RelayOut(buf, sizeof(buf), -1, 0, now);  /* straight to the members connected directly */
        return;
    }
    EnterCriticalSection(&s_lock);
    for (i = 0; i < NET_MAX_PEERS; i++) {
        if (s_peers[i].id != 0 && now - s_peers[i].heardAt < 10000)
            addrs[n++] = s_peers[i].addr;
    }
    LeaveCriticalSection(&s_lock);
    for (i = 0; i < n; i++)
        net_SendTo(s_sock, buf, sizeof(buf), &addrs[i]);
}

/* The reading thread: answer an NK_PING (h, from where it came), or take an NK_PONG's round trip */
static void net_PingPong(const NetHeader *h, const char *payload, const struct sockaddr_in *from)
{
    char buf[sizeof(NetHeader) + 4];
    unsigned int stamp, rtt;
    NetPeer *p;

    if (h->size < 4)
        return;
    memcpy(&stamp, payload, 4);
    if (h->kind == NK_PING) {
        net_Header((NetHeader *)buf, NK_PONG, s_unit, 0, h->from, 4);
        memcpy(buf + sizeof(NetHeader), &stamp, 4);
        if (s_relay) {
            net_RelayOut(buf, sizeof(buf), h->unit < SCALEFX_NET_UNITS ? (int)h->unit : -1, 0, GetTickCount());
        } else {
            net_SendTo(s_sock, buf, sizeof(buf), from);
        }
        return;
    }
    if (h->to != s_id)
        return;
    rtt = net_NowUs() - stamp;
    if (rtt > 5000000u)
        return;  /* from before a clock wrap, or nonsense */
    EnterCriticalSection(&s_lock);
    p = net_FindPeer(h->from);
    if (p != NULL) {
        p->rtt[p->rttNext] = rtt ? rtt : 1;
        p->rttNext = (p->rttNext + 1) % NET_RTT_KEEP;
        p->rttAt = GetTickCount();
    }
    LeaveCriticalSection(&s_lock);
}

/* The input delay that keeps a race at full speed over the round trips measured lately to the
   peers heard from lately (1-6). In lockstep the units settle into whatever phase between their
   frames the trips allow, and around any two units a frame's controls go one way in each: so the
   race holds 30 frames a second while D frames cover half the round trip plus the work a frame
   does before its controls go out (workUs, src/net_link.c measures it): D = ceil((rtt / 2 + work)
   / frame). Checked with lancheck.py --lobby (2026-12-02; docs/port.md, "Choosing the delay"). Each
   peer's round trip is its second-worst of the last NET_RTT_KEEP, so that one late answer doesn't
   add a frame to the whole race. *worstMs gets the round trip used in ms (0: none measured, or
   under half a millisecond). */
int __cdecl port_NetSuggestDelay(int *worstMs, int workUs)
{
    unsigned int worst = 0, first, second, r;
    DWORD now = GetTickCount();
    int i, k, d, n;

    if (s_sock == INVALID_SOCKET) {
        if (worstMs)
            *worstMs = 0;
        return 1;
    }
    EnterCriticalSection(&s_lock);
    for (i = 0; i < NET_MAX_PEERS; i++) {
        if (s_peers[i].id == 0 || now - s_peers[i].rttAt > 10000 || now - s_peers[i].heardAt > 10000)
            continue;
        first = second = 0;
        n = 0;
        for (k = 0; k < NET_RTT_KEEP; k++) {
            r = s_peers[i].rtt[k];
            if (r == 0)
                continue;
            n++;
            if (r > first) {
                second = first;
                first = r;
            } else if (r > second) {
                second = r;
            }
        }
        r = n >= 2 ? second : first;
        if (r > worst)
            worst = r;
    }
    LeaveCriticalSection(&s_lock);
    if (worstMs)
        *worstMs = (int)((worst + 500) / 1000);
    if (workUs < 0)
        workUs = 0;
    d = (int)((worst / 2 + (unsigned int)workUs + NET_FRAME_US - 1) / NET_FRAME_US);
    if (d < 1)
        d = 1;
    return d > 6 ? 6 : d;
}

/* The LOBBY page (platform/menu_lobby.c): the round trip to the machine that is unit (0-7), in
   ms, as port_NetSuggestDelay takes it (the second-worst of the last NET_RTT_KEEP); -1 when none
   was measured in the last 10 seconds. At least 1 when there is one. */
int __cdecl port_NetPeerRttMs(int unit)
{
    unsigned int first, second, r;
    DWORD now = GetTickCount();
    int i, k, n, ms = -1;

    if (s_sock == INVALID_SOCKET || !s_lockReady)
        return -1;
    EnterCriticalSection(&s_lock);
    for (i = 0; i < NET_MAX_PEERS; i++) {
        if (s_peers[i].id == 0 || s_peers[i].unit != (unsigned int)unit || now - s_peers[i].rttAt > 10000)
            continue;
        first = second = 0;
        n = 0;
        for (k = 0; k < NET_RTT_KEEP; k++) {
            r = s_peers[i].rtt[k];
            if (r == 0)
                continue;
            n++;
            if (r > first) {
                second = first;
                first = r;
            } else if (r > second) {
                second = r;
            }
        }
        if (n) {
            r = n >= 2 ? second : first;
            ms = (int)((r + 500) / 1000);
            if (ms < 1)
                ms = 1;
        }
        break;
    }
    LeaveCriticalSection(&s_lock);
    return ms;
}

/* The reading thread, every pass: send the last datagram to the group or a unit again when
   nothing has followed it for s_resendMs (see the top) */
static void net_QuickResend(void)
{
    static NetLast copy;
    unsigned char wrapped[sizeof(copy.data) + 64];
    DWORD now = GetTickCount();
    int i, go = 0, wlen;

    if (s_resendMs == 0)
        return;
    EnterCriticalSection(&s_lock);
    if (s_last.used && now - s_last.resentAt >= (DWORD)s_resendMs && now - s_last.at <= NET_RESEND_FOR) {
        s_last.resentAt = now;
        copy = s_last;
        go = 1;
    }
    LeaveCriticalSection(&s_lock);
    if (!go)
        return;
    s_resent++;
    for (i = 0; i < copy.n; i++)
        net_SendTo(s_sock, copy.data, copy.len, &copy.addrs[i]);
    if (copy.relayDest != NET_RELAY_NONE) {
        wlen = lobby_Wrap(wrapped, sizeof(wrapped), copy.data, copy.len, copy.relayDest);
        if (wlen > 0 && !net_Lost())
            lobby_Send(s_sock, wrapped, wlen);
    }
}

/* the reading thread: answer probes, queue the game's messages */
static DWORD WINAPI net_Reader(LPVOID unused)
{
    char raw[sizeof(NetHeader) + NET_MAX_PAYLOAD + 1500];
    char *buf = raw;
    NetHeader *h;
    NetHeader taken;
    struct sockaddr_in from;
    int fromLen, len, i, oldest, at, item, direct;
    fd_set set;
    struct timeval wait;
    NetPeer *p;
    NetQueued *q;

    (void)unused;
    net_Header(&taken, NK_TAKEN, s_unit, 0, 0, 0);
    while (s_running) {
        if (s_relay) {
            lobby_Tick(s_sock);
            net_Punch();
        }
        net_QuickResend();
        net_Ping();
        FD_ZERO(&set);
        FD_SET(s_sock, &set);
        wait.tv_sec = 0;
        wait.tv_usec = 10000;
        if (select(0, &set, NULL, NULL, &wait) <= 0)
            continue;
        fromLen = sizeof(from);
        len = recvfrom(s_sock, raw, sizeof(raw), 0, (struct sockaddr *)&from, &fromLen);
        if (len < 0)
            continue;
        buf = raw;
        at = 0;
        direct = -1;
        if (s_relay && !lobby_IsServer(&from)) {
            /* a member connected directly, from the address the server gave for it (see the top) */
            direct = net_DirectFrom(&from);
            if (direct < 0 || (s_punchFail >= 0 && GetTickCount() - s_openAt >= (DWORD)s_punchFail * 1000))
                continue;
        } else if (s_relay) {
            /* the lobby's server: its control messages, or a member's datagram it relays */
            at = lobby_Unwrap((const unsigned char *)raw, len);
            if (at < 0) {
                lobby_Control(s_sock, (const unsigned char *)raw, len);
                continue;
            }
            lobby_Heard();
            buf = raw + at;
            len -= at;
        }
        /* each message of the datagram, oldest first */
        for (; len >= (int)sizeof(NetHeader); buf += item, len -= item) {
            h = (NetHeader *)buf;
            if (!net_Valid(h, len)) {
                static int told;

                /* another version of the port: it can't link with this one, so say so once */
                if (!told && len >= (int)sizeof(NetHeader) && h->magic == NET_MAGIC
                    && h->protocol != NET_PROTOCOL) {
                    told = 1;
                    s_otherVersion = h->protocol;
                    printf("port: net: %s runs another version of the port (link protocol %u, this one %u): "
                           "it can't link with this one\n", inet_ntoa(from.sin_addr), (unsigned int)h->protocol,
                           NET_PROTOCOL);
                    fflush(stdout);
                }
                break;
            }
            item = (int)sizeof(NetHeader) + h->size;
            if (h->size > NET_MAX_PAYLOAD || item > len)
                break;
            if (direct >= 0 && h->unit != (unsigned int)direct)
                break;  /* straight from a given address: only that member's own */
            if (h->kind == NK_PUNCH || h->kind == NK_PUNCHED) {
                net_PunchIn(h, buf + sizeof(NetHeader), &from, direct);
                continue;
            }
            if (h->kind == NK_PROBE) {
                if (h->unit == s_unit) {
                    net_SendTo(s_sock, (const char *)&taken, sizeof(taken), &from);
                    net_Log("probe for unit %d from %08X: taken", s_unit + 1, h->from);
                }
                continue;
            }
            if (h->kind == NK_PING || h->kind == NK_PONG) {
                net_PingPong(h, buf + sizeof(NetHeader), &from);
                continue;
            }
            if (h->kind != NK_GAME || (h->to != 0 && h->to != s_id))
                continue;
            /* the game's link indexes its tables by the sender's unit, a u16 at SCALEFX_NET_UNIT_AT
               in its message (scalefx_game.h) */
            if (h->unit >= SCALEFX_NET_UNITS || h->size < SCALEFX_NET_UNIT_AT + 2
                || *(unsigned short *)(buf + sizeof(NetHeader) + SCALEFX_NET_UNIT_AT) >= SCALEFX_NET_UNITS)
                continue;
            if (h->unit == s_unit && !s_duplicate) {
                s_duplicate = h->from;
                net_Log("%08X at %s is unit %d too", h->from, inet_ntoa(from.sin_addr), s_unit + 1);
            }
            EnterCriticalSection(&s_lock);
            p = net_FindPeer(h->from);
            if (p == NULL) {
                oldest = 0;
                for (i = 0; i < NET_MAX_PEERS; i++) {
                    if (s_peers[i].id == 0) {
                        oldest = i;
                        break;
                    }
                    if (s_peers[i].heardAt - s_peers[oldest].heardAt > 0x80000000u)
                        oldest = i;
                }
                p = &s_peers[oldest];
                memset(p, 0, sizeof(*p));
                p->id = h->from;
                p->lastSeq = h->seq - 1;
                net_Log("peer %08X unit %d at %s:%d", h->from, h->unit + 1, inet_ntoa(from.sin_addr),
                        ntohs(from.sin_port));
            }
            if (net_FirstCopy(p, h->seq)) {
                p->addr = from;
                p->unit = h->unit;
                p->heardAt = GetTickCount();
                if (s_queueCount == NET_QUEUE) {
                    s_dropped++;
                } else {
                    q = &s_queue[(s_queueHead + s_queueCount) % NET_QUEUE];
                    q->len = h->size;
                    memcpy(q->data, buf + sizeof(NetHeader), h->size);
                    s_queueCount++;
                    if (s_log && h->size >= 4)
                        net_Log("recv seq %u from %08X type %u size %d%s", h->seq, h->from,
                                ((unsigned short *)q->data)[1], h->size, item == len ? "" : " (rode along)");
                }
            }
            LeaveCriticalSection(&s_lock);
        }
    }
    return 0;
}

/* Open the link's socket. *unit: 0-7, or -1 to find one (see the top), with prefer (0-7, -1
   none) tried first; the unit taken goes back in *unit. Returns this machine's id (never 0), or 0
   on failure (port_NetFailReason says why). */
unsigned int __cdecl port_NetOpen(int *unit, int prefer)
{
    LARGE_INTEGER t;
    int order[SCALEFX_NET_UNITS + 1], n = 0, i, u;
    SOCKET s = INVALID_SOCKET;

    if (s_sock != INVALID_SOCKET) {
        *unit = s_unit;
        return s_id;
    }
    if (!net_Startup()) {
        strcpy(s_failReason, "WINSOCK DIDN'T START");
        return 0;
    }
    QueryPerformanceCounter(&t);
    s_id = (unsigned int)(t.QuadPart ^ (t.QuadPart >> 32)) * 2654435761u ^ GetCurrentProcessId();
    s_id &= 0x7FFFFFFF;  /* net_link keeps it in an int */
    if (s_id == 0)
        s_id = 1;
    s_relay = 0;
    if (lobby_Wanted()) {
        /* an internet lobby: any free port, and the lobby's unit */
        s = net_BindPort(0);
        if (s == INVALID_SOCKET) {
            strcpy(s_failReason, "NO UDP PORT FOR THE LOBBY");
            return 0;
        }
        if (!lobby_Open(s, &u, s_id, s_failReason, sizeof(s_failReason))) {
            fprintf(stderr, "port: lobby: %s\n", s_failReason);
            closesocket(s);
            return 0;
        }
        *unit = u;
        s_relay = 1;
    } else if (*unit >= 0) {
        s = net_Bind(*unit);
        if (s == INVALID_SOCKET) {
            sprintf(s_failReason, "UNIT %d IS ALREADY RUNNING ON THIS PC", *unit + 1);
            fprintf(stderr, "port: net: can't listen on UDP port %d: is unit %d already running on "
                            "this PC?\n", s_base + *unit, *unit + 1);
            return 0;
        }
        u = *unit;
    } else {
        if (prefer >= 0 && prefer < SCALEFX_NET_UNITS)
            order[n++] = prefer;
        for (i = 0; i < SCALEFX_NET_UNITS; i++) {
            if (i != prefer)
                order[n++] = i;
        }
        for (i = 0, u = -1; i < n && u < 0; i++) {
            s = net_Bind(order[i]);
            if (s == INVALID_SOCKET) {
                net_Log("probe unit %d: in use on this PC", order[i] + 1);
                continue;
            }
            if (net_Probe(s, order[i])) {
                u = order[i];
            } else {
                closesocket(s);
                s = INVALID_SOCKET;
            }
        }
        if (u < 0) {
            strcpy(s_failReason, "ALL EIGHT UNITS ARE TAKEN");
            fprintf(stderr, "port: net: all %d units are taken\n", SCALEFX_NET_UNITS);
            return 0;
        }
        *unit = u;
    }
    s_sock = s;
    s_unit = u;
    s_seq = 0;
    s_duplicate = 0;
    memset(s_peers, 0, sizeof(s_peers));
    s_queueHead = s_queueCount = 0;
    memset(s_history, 0, sizeof(s_history));
    memset(&s_last, 0, sizeof(s_last));
    memset(s_direct, 0, sizeof(s_direct));
    s_sentDirect = s_sentRelayed = 0;
    s_openAt = GetTickCount();
    if (!s_lockReady) {
        InitializeCriticalSection(&s_lock);
        s_lockReady = 1;
    }
    s_running = 1;
    s_thread = CreateThread(NULL, 0, net_Reader, NULL, 0, NULL);
    if (s_relay) {
        printf("port: net: unit %d through the lobby's relay, id %08X\n", u + 1, s_id);
        net_Log("open unit %d through the lobby's relay, id %08X", u + 1, s_id);
    } else {
        printf("port: net: unit %d on UDP port %d, id %08X\n", u + 1, s_base + u, s_id);
        net_Log("open unit %d port %d id %08X", u + 1, s_base + u, s_id);
    }
    return s_id;
}

void __cdecl port_NetClose(void)
{
    if (s_sock == INVALID_SOCKET)
        return;
    net_Log("close: sent %u received %u dropped %u, resent quickly %u", s_sent, s_received, s_dropped, s_resent);
    if (s_relay)
        net_Log("close: datagrams straight to members %u, through the relay %u", s_sentDirect, s_sentRelayed);
    s_running = 0;
    if (s_thread != NULL) {
        WaitForSingleObject(s_thread, 1000);
        CloseHandle(s_thread);
        s_thread = NULL;
    }
    if (s_relay)
        lobby_Leave(s_sock);
    closesocket(s_sock);
    s_sock = INVALID_SOCKET;
    WSACleanup();
}

/* Real time in 60ths of a second, for the link's timers (net_comm_port.c): the PC's game timers
   count frames (ht_GetTicks), which stand still inside the link's waits */
unsigned int __cdecl port_NetRealTicks(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;

    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (unsigned int)(now.QuadPart * 60 / freq.QuadPart);
}

int __cdecl port_NetIsOpen(void)
{
    return s_sock != INVALID_SOCKET;
}

/* the id of another machine heard using this unit's number, or 0 */
unsigned int __cdecl port_NetDuplicate(void)
{
    return s_duplicate;
}

/* keep the datagram net_Send is sending for the quick resend */
static void net_KeepLast(int relayDest, const char *data, int len, const struct sockaddr_in *addrs, int n, DWORD now)
{
    if (len > (int)sizeof(s_last.data))
        return;
    EnterCriticalSection(&s_lock);
    s_last.used = 1;
    s_last.at = s_last.resentAt = now;
    s_last.relayDest = relayDest;
    s_last.len = len;
    memcpy(s_last.data, data, len);
    s_last.n = n;
    if (n > 0)
        memcpy(s_last.addrs, addrs, n * sizeof(*addrs));
    LeaveCriticalSection(&s_lock);
}

/* Send size bytes to the machine whose id is to, to everyone (to 0), or with peers set to every
   peer heard from and no one else (the group, see the top). */
static int net_SendNow(unsigned int to, const void *msg, int size, int peers);

static int net_Send(unsigned int to, const void *msg, int size, int peers)
{
    int ok;

    if (s_loseCount && size >= 4 && ((const unsigned short *)msg)[1] == s_loseType) {
        s_loseCount--;
        s_loseNow = 1;
    }
    ok = net_SendNow(to, msg, size, peers);
    if (s_loseNow && s_log)
        net_Log("lost on purpose (--net-lose): seq %u", s_seq);
    s_loseNow = 0;
    return ok;
}

static int net_SendNow(unsigned int to, const void *msg, int size, int peers)
{
    char out[sizeof(NetHeader) + NET_MAX_PAYLOAD + NET_DATAGRAM_MAX];
    char *buf;
    NetHeader *h;
    struct sockaddr_in addrs[NET_MAX_PEERS];
    unsigned int units[NET_MAX_PEERS];
    int len, i, k, n = 0, direct = 0, ahead = 0;
    NetSent *old, *keep;
    unsigned int skip = 0, now = GetTickCount();

    if (s_sock == INVALID_SOCKET || size < 0 || size > NET_MAX_PAYLOAD)
        return 0;
    /* the last messages sent the same way ride along in front, oldest first (see the top) */
    if (to != 0 || peers) {
        for (k = NET_BUNDLE; k >= 1; k--) {
            if (k > s_bundle)
                continue;
            old = &s_history[(s_historyNext + NET_BUNDLE - k) % NET_BUNDLE];
            if (old->len == 0 || old->to != to || old->peers != peers || now - old->at > NET_BUNDLE_AGE
                || ahead + old->len + (int)sizeof(NetHeader) + size > NET_DATAGRAM_MAX)
                continue;
            memcpy(out + ahead, old->data, old->len);
            ahead += old->len;
        }
    }
    buf = out + ahead;
    h = (NetHeader *)buf;
    net_Header(h, NK_GAME, s_unit, ++s_seq, to, size);
    memcpy(buf + sizeof(NetHeader), msg, size);
    len = (int)sizeof(NetHeader) + size;
    if (to != 0 || peers) {
        keep = &s_history[s_historyNext];
        s_historyNext = (s_historyNext + 1) % NET_BUNDLE;
        keep->to = to;
        keep->peers = peers;
        keep->at = now;
        keep->len = len;
        memcpy(keep->data, buf, len);
    }
    buf = out;
    len += ahead;
    s_sent++;
    if (s_log && size >= 4)
        net_Log("send seq %u to %08X type %u size %d", h->seq, to, ((unsigned short *)msg)[1], size);
    EnterCriticalSection(&s_lock);
    for (i = 0; i < NET_MAX_PEERS; i++) {
        if (s_peers[i].id != 0 && (to == 0 || s_peers[i].id == to)) {
            units[n] = s_peers[i].unit;
            addrs[n++] = s_peers[i].addr;
            if (to != 0)
                direct = 1;
            else if (now - s_peers[i].heardAt < NET_PEER_LIVE && s_peers[i].unit < SCALEFX_NET_UNITS)
                skip |= 1u << s_peers[i].unit;  /* it gets its copy below */
        }
    }
    LeaveCriticalSection(&s_lock);
    if (s_relay) {
        /* once, to the relay: for the unit of the machine it's for, else every other member
           (the group is every member: each unit joins it through messages of its own); or
           straight to those connected directly (net_RelayOut) */
        return net_RelayOut(buf, len, direct && units[0] < SCALEFX_NET_UNITS ? (int)units[0] : -1, to != 0 || peers, now);
    }
    if (direct) {
        net_KeepLast(NET_RELAY_NONE, buf, len, addrs, 1, now);
        net_SendTo(s_sock, buf, len, &addrs[0]);
        return 1;
    }
    if (peers)
        net_KeepLast(NET_RELAY_NONE, buf, len, addrs, n, now);
    if (!peers)
        net_SendToEveryone(s_sock, buf, len, skip);
    for (i = 0; i < n; i++)
        net_SendTo(s_sock, buf, len, &addrs[i]);
    return 1;
}

int __cdecl port_NetSend(unsigned int to, const void *msg, int size)
{
    return net_Send(to, msg, size, 0);
}

/* to the group: every peer heard from */
int __cdecl port_NetSendPeers(const void *msg, int size)
{
    return net_Send(0, msg, size, 1);
}

/* The next message for this machine: its payload into msg (up to max bytes), and its size, or -1
   when there are none left. */
int __cdecl port_NetReceive(void *msg, int max)
{
    NetQueued *q;
    int len = -1;

    if (s_sock == INVALID_SOCKET)
        return -1;
    EnterCriticalSection(&s_lock);
    while (s_queueCount > 0 && len < 0) {
        q = &s_queue[s_queueHead];
        s_queueHead = (s_queueHead + 1) % NET_QUEUE;
        s_queueCount--;
        if (q->len > max) {
            s_dropped++;
            continue;
        }
        memcpy(msg, q->data, q->len);
        len = q->len;
        s_received++;
    }
    LeaveCriticalSection(&s_lock);
    return len;
}
