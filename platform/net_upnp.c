/* net_upnp.c - asking the router to open the hosted game's port (UPnP; docs/port.md, "Opening the
 * router's port").
 *
 * A game hosted on the LOBBY page (net_lobby.c, lobby_HostStart) listens on one UDP port, 27960
 * or the next free up to 27963, and over the internet the guests reach it only if the router
 * forwards that port to this PC. With the open-port setting on (OPEN ROUTER PORT, off by default:
 * a program opening the router by itself is a security question for the player to decide), a
 * thread of this file asks the router through UPnP (miniupnpc, fetched with the port's build:
 * cmake/deps.cmake) to forward the port while the game is hosted, and to stop when it ends.
 *
 * The mapping is UDP only, the hosted port to the same port on the address this PC reaches the
 * router from, with a lease of an hour, renewed every half hour while the game is hosted: if the
 * game is killed or crashes, the router closes it by itself within the hour. A router that takes
 * only permanent mappings (UPnP error 725) gets one, which the close removes. Before adding, the
 * router is asked what the port already forwards: a mapping to another PC (UPnP error 718, or
 * one listed) isn't touched.
 *
 * The LOBBY page (pcmenu.cpp) shows where it got (port_UpnpState): asking, open with the router's
 * internet address (the one guests join), or why not: no router answered, the router refused,
 * another PC has the port, or the router has no public address of its own (another router or the
 * provider's NAT in front of it, which UPnP can't open). The console says the same.
 *
 * Thread use: port_UpnpOpen and port_UpnpClose come from net_lobby.c's hosting (the main thread
 * or the reading thread), port_UpnpSetEnabled from the settings (the main thread); the work, a
 * few seconds of waiting on the router, runs on the thread. One thread at a time: an open while
 * one runs closes it first. port_UpnpClose waits up to 3 s for the mapping's removal (the router
 * answers in milliseconds; if it doesn't, the lease ends it). */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <miniupnpc.h>
#include <upnpcommands.h>
#include <upnperrors.h>

#include "scalefx_game.h"  /* SCALEFX_GAME_NAME */

#define UPNP_LEASE "3600"           /* seconds: the router closes it by itself after an hour */
#define UPNP_RENEW_MS (30 * 60 * 1000)
#define UPNP_DISCOVER_MS 2000       /* how long the routers have to answer the search */
#define UPNP_CLOSE_WAIT_MS 3000

/* one thread's work: its port, the event that ends it (removing the mapping), and its number.
   Freed by whichever of the thread and upnp_Stop is done with it last (refs): a thread that
   outlives upnp_Stop's wait (a router slow to answer) still ends, and its status no longer
   counts (gen) */
typedef struct UpnpJob {
    int port;
    LONG gen;
    HANDLE stop;
    volatile LONG refs;
} UpnpJob;

static volatile LONG s_enabled;     /* the setting (port_UpnpSetEnabled) */
static volatile LONG s_wantPort;    /* the hosted port, 0 none (port_UpnpOpen/Close) */
static volatile LONG s_state;       /* port_UpnpState */
static volatile LONG s_code;        /* the router's error, with state 4 */
static volatile LONG s_gen;         /* the job whose status counts */
static char s_external[48];         /* the router's internet address, with state 2 */
static SRWLOCK s_lock = SRWLOCK_INIT;  /* s_thread and s_job: the main and the reading thread */
static HANDLE s_thread;
static UpnpJob *s_job;
static int s_exitHooked;
static char s_root[256];            /* --upnp-root: a router's description URL, not searched for */

int addr_is_reserved(const char *addr);  /* miniupnpc's (src/addr_is_reserved.h, not installed) */

/* --upnp-root URL: use the router whose description is at URL instead of searching (for tests
   against a stand-in router: port_hydro/tools/upnpcheck.py) */
void __cdecl port_UpnpSetRoot(const char *url)
{
    snprintf(s_root, sizeof(s_root), "%s", url ? url : "");
}

static void upnp_Say(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    printf("port: upnp: ");
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);
}

/* what the router forwards the port to now: 1 this PC (lan), 0 nothing, -1 another PC */
static int upnp_Holder(const struct UPNPUrls *urls, const struct IGDdatas *data, const char *port, const char *lan)
{
    char client[64] = "", inPort[8] = "", desc[80] = "", enabled[8] = "", lease[16] = "";

    if (UPNP_GetSpecificPortMappingEntry(urls->controlURL, data->first.servicetype, port, "UDP", NULL, client,
                                         inPort, desc, enabled, lease) != UPNPCOMMAND_SUCCESS)
        return 0;
    return strcmp(client, lan) == 0 && strcmp(inPort, port) == 0 ? 1 : -1;
}

static void upnp_Release(UpnpJob *job)
{
    if (InterlockedDecrement(&job->refs) == 0) {
        CloseHandle(job->stop);
        free(job);
    }
}

/* the thread's status, if it's still the one that counts */
static void upnp_Set(const UpnpJob *job, int state, int code, const char *external)
{
    if (job->gen != s_gen)
        return;
    if (external != NULL)
        snprintf(s_external, sizeof(s_external), "%s", external);
    InterlockedExchange(&s_code, code);
    InterlockedExchange(&s_state, state);
}

static void upnp_Work(UpnpJob *job)
{
    int port = job->port, err = 0, r, mapped = 0, permanent = 0;
    char portText[8], lan[64] = "", wan[64] = "";
    struct UPNPDev *devs;
    struct UPNPUrls urls;
    struct IGDdatas data;

    snprintf(portText, sizeof(portText), "%d", port);
    memset(&urls, 0, sizeof(urls));
    memset(&data, 0, sizeof(data));
    if (s_root[0]) {
        /* --upnp-root: this router's description, no search (port_hydro/tools/upnpcheck.py's) */
        r = 0;
        if (UPNP_GetIGDFromUrl(s_root, &urls, &data, lan, sizeof(lan))) {
            r = UPNP_CONNECTED_IGD;
            if (UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, wan) != UPNPCOMMAND_SUCCESS)
                wan[0] = 0;
            else if (addr_is_reserved(wan))
                r = UPNP_PRIVATEIP_IGD;
        }
    } else {
        devs = upnpDiscover(UPNP_DISCOVER_MS, NULL, NULL, 0, 0, 2, &err);
        if (devs == NULL) {
            upnp_Say("no router answered (UDP %d not opened)", port);
            upnp_Set(job, 3, 0, NULL);
            return;
        }
        r = UPNP_GetValidIGD(devs, &urls, &data, lan, sizeof(lan), wan, sizeof(wan));
        freeUPNPDevlist(devs);
    }
    if (r != UPNP_CONNECTED_IGD && r != UPNP_PRIVATEIP_IGD) {
        if (r != 0)
            FreeUPNPUrls(&urls);
        upnp_Say("no router that opens ports answered (UDP %d not opened)", port);
        upnp_Set(job, 3, 0, NULL);
        return;
    }
    if (r == UPNP_PRIVATEIP_IGD) {
        /* the router's own internet address is a private one: another router, or the provider's
           NAT, is in front of it, and a port opened here isn't reachable from the internet */
        upnp_Say("the router's internet address %s is a private one: UDP %d not opened", wan, port);
        FreeUPNPUrls(&urls);
        upnp_Set(job, 5, 0, NULL);
        return;
    }
    if (upnp_Holder(&urls, &data, portText, lan) < 0) {
        upnp_Say("UDP %d already goes to another PC: not changed", port);
        FreeUPNPUrls(&urls);
        upnp_Set(job, 6, 0, NULL);
        return;
    }
    for (;;) {
        r = UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, portText, portText, lan, SCALEFX_GAME_NAME,
                                "UDP", NULL, permanent ? "0" : UPNP_LEASE);
        if (r == 725 && !permanent) {  /* OnlyPermanentLeasesSupported */
            permanent = 1;
            continue;
        }
        if (r != UPNPCOMMAND_SUCCESS) {
            if (!mapped) {
                upnp_Say("the router refused UDP %d: error %d %s", port, r, strupnperror(r) ? strupnperror(r) : "");
                upnp_Set(job, r == 718 ? 6 : 4, r, NULL);
                FreeUPNPUrls(&urls);
                return;
            }
            upnp_Say("renewing UDP %d failed: error %d %s", port, r, strupnperror(r) ? strupnperror(r) : "");
        } else if (!mapped) {
            mapped = 1;
            if (UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, wan) != UPNPCOMMAND_SUCCESS)
                wan[0] = 0;
            upnp_Set(job, 2, 0, wan);
            upnp_Say("the router forwards UDP %d: guests join at %s", port, wan[0] ? wan : "its internet address");
        }
        if (WaitForSingleObject(job->stop, UPNP_RENEW_MS) == WAIT_OBJECT_0)
            break;
    }
    r = UPNP_DeletePortMapping(urls.controlURL, data.first.servicetype, portText, "UDP", NULL);
    upnp_Say(r == UPNPCOMMAND_SUCCESS ? "closed UDP %d on the router" : "closing UDP %d on the router failed",
             port);
    FreeUPNPUrls(&urls);
}

static DWORD WINAPI upnp_Thread(LPVOID arg)
{
    UpnpJob *job = (UpnpJob *)arg;

    upnp_Work(job);
    upnp_Release(job);
    return 0;
}

/* end the thread, removing its mapping (port_UpnpClose, a new open, the exit); s_lock held */
static void upnp_StopLocked(void)
{
    if (s_thread == NULL)
        return;
    InterlockedIncrement(&s_gen);  /* what it says from now on doesn't count */
    SetEvent(s_job->stop);
    WaitForSingleObject(s_thread, UPNP_CLOSE_WAIT_MS);
    CloseHandle(s_thread);
    upnp_Release(s_job);
    s_thread = NULL;
    s_job = NULL;
}

static void upnp_Stop(void)
{
    AcquireSRWLockExclusive(&s_lock);
    upnp_StopLocked();
    ReleaseSRWLockExclusive(&s_lock);
}

static void upnp_AtExit(void)
{
    upnp_Stop();
}

static void upnp_Start(int port)
{
    UpnpJob *job;

    AcquireSRWLockExclusive(&s_lock);
    upnp_StopLocked();
    InterlockedExchange(&s_state, 0);
    job = (UpnpJob *)calloc(1, sizeof(*job));
    if (job != NULL && (job->stop = CreateEventA(NULL, TRUE, FALSE, NULL)) != NULL) {
        job->port = port;
        job->gen = InterlockedIncrement(&s_gen);
        job->refs = 2;  /* the thread's and s_job's */
        InterlockedExchange(&s_code, 0);
        InterlockedExchange(&s_state, 1);
        if (!s_exitHooked) {
            s_exitHooked = 1;
            atexit(upnp_AtExit);
        }
        s_thread = CreateThread(NULL, 0, upnp_Thread, job, 0, NULL);
        if (s_thread != NULL) {
            s_job = job;
        } else {
            InterlockedExchange(&s_state, 0);
            CloseHandle(job->stop);
            free(job);
        }
    } else {
        free(job);
    }
    ReleaseSRWLockExclusive(&s_lock);
}

/* the hosted game's port is open for guests (net_lobby.c, lobby_HostStart): forward it, if the
   setting is on */
void __cdecl port_UpnpOpen(int port)
{
    InterlockedExchange(&s_wantPort, port);
    if (s_enabled)
        upnp_Start(port);
}

/* the hosted game ended (lobby_HostStop): stop forwarding */
void __cdecl port_UpnpClose(void)
{
    InterlockedExchange(&s_wantPort, 0);
    upnp_Stop();
    InterlockedExchange(&s_state, 0);
}

/* the open-port setting (settings_sdl.c), live: turned on while hosting, it opens the port;
   turned off, it closes it */
void __cdecl port_UpnpSetEnabled(int on)
{
    if (!on == !s_enabled)
        return;
    InterlockedExchange(&s_enabled, on != 0);
    if (on && s_wantPort)
        upnp_Start(s_wantPort);
    else if (!on) {
        upnp_Stop();
        InterlockedExchange(&s_state, 0);
    }
}

/* 0 off (the setting, or not hosting), 1 asking the router, 2 open (external: the router's
   internet address, "" if it didn't say), 3 no router that opens ports answered, 4 the router
   refused (*code: its UPnP error), 5 the router has no public address, 6 another PC has the port */
int __cdecl port_UpnpState(char *external, int cap, int *code)
{
    int state = (int)s_state;

    if (external != NULL && cap > 0)
        snprintf(external, (size_t)cap, "%s", state == 2 ? s_external : "");
    if (code != NULL)
        *code = (int)s_code;
    return state;
}
