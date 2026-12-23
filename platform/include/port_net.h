/* port_net.h - the link's UDP transport (platform/net_udp.c), for a game's link driver: Hydro's
 * net_comm_port.c (which declares what it uses itself), Offroad's ws_port.c.
 *
 * A unit is 0 to SCALEFX_NET_UNITS - 1 (scalefx_game.h); unit N listens on UDP port base + N,
 * base SCALEFX_NET_PORT unless --net-port. A machine is known by the random id port_NetOpen draws.
 * Every function is __cdecl, whatever the game's default.
 */
#ifndef PORT_NET_H
#define PORT_NET_H

#ifdef __cplusplus
extern "C" {
#endif

/* Open the link's socket. *unit: 0 to SCALEFX_NET_UNITS - 1, or -1 to find a free one (prefer, or
   -1, tried first); the unit taken comes back in *unit. Returns this machine's id, or 0 on failure
   (port_NetFailReason says why). */
unsigned int __cdecl port_NetOpen(int *unit, int prefer);
void __cdecl port_NetClose(void);
int __cdecl port_NetIsOpen(void);
const char *__cdecl port_NetFailReason(void);
/* another machine's id that claims this unit too, or 0 */
unsigned int __cdecl port_NetDuplicate(void);

/* to one machine (its id), or with to 0 to everyone the link reaches; 1 if it went */
int __cdecl port_NetSend(unsigned int to, const void *msg, int size);
/* to every peer heard from */
int __cdecl port_NetSendPeers(const void *msg, int size);
/* the next message's payload into msg (up to max bytes), and its size; -1 when there are none */
int __cdecl port_NetReceive(void *msg, int max);

/* the command line's settings, before port_NetOpen */
void __cdecl port_NetSetBasePort(int port);
int __cdecl port_NetAddPeer(const char *spec);
int __cdecl port_NetSetBind(const char *addr);
void __cdecl port_NetSetLog(const char *path);
void __cdecl port_NetSetResend(int ms);
void __cdecl port_NetSetBundle(int n);
void __cdecl port_NetSetLoss(int pct);
void __cdecl port_NetSetLose(int type, int count);
void __cdecl port_NetSetPunchFail(int secs);

/* clocks and round trips */
unsigned int __cdecl port_NetNowUs(void);
unsigned int __cdecl port_NetRealTicks(void);
unsigned int __cdecl port_NetOtherVersion(void);
int __cdecl port_NetDirectRoute(int unit);
int __cdecl port_NetSuggestDelay(int *worstMs, int workUs);
int __cdecl port_NetPeerRttMs(int unit);

#ifdef __cplusplus
}
#endif

#endif
