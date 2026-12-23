/* net_lobby.h - the internet lobby's client (net_lobby.c), for net_udp.c */
#ifndef NET_LOBBY_H
#define NET_LOBBY_H

int lobby_Wanted(void);
int lobby_Kicked(void);
void lobby_Heard(void);  /* the reading thread: the server sent something */
int lobby_Open(SOCKET s, int *unit, unsigned int id, char *why, size_t whyCap);
int lobby_IsServer(const struct sockaddr_in *from);
void lobby_Control(SOCKET s, const unsigned char *pkt, int n);
void lobby_Tick(SOCKET s);
int lobby_Wrap(unsigned char *out, int cap, const void *datagram, int len, int dest);
int lobby_Unwrap(const unsigned char *pkt, int n);
int lobby_Send(SOCKET s, const unsigned char *pkt, int n);
void lobby_Leave(SOCKET s);
unsigned int lobby_Others(void);  /* the other members' units, as the last "members" named them (bits) */

/* net_udp.c: direct connections (docs/port.md, "Direct connections"). net_lobby.c's reading-thread
   side gives the addresses the server's "peers" named, addrs[u] for each unit u in mask (mask 0:
   none, every pair back on the relay). */
void net_DirectSet(const struct sockaddr_in *addrs, unsigned int mask);

/* net_upnp.c: the hosted game's port on the router */
void __cdecl port_UpnpOpen(int port);
void __cdecl port_UpnpClose(void);

#endif
