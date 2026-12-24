# Internet lobby protocol (HydroThunderOnline's master server)

The protocol of the ports' internet lobbies (`platform/net_lobby.c`). It is
HydroThunderOnline's lobby master and relay (`github.com/LANCommander/HydroThunderOnline`, MIT,
© 2026 Pat Hartl), used under that licence (`THIRD-PARTY-NOTICES.md`). This page
describes it in our own words from a read-through of `port/server` and `port/common` at commit
`5c39c6b` (2026-12-02), as far as a client needs it. Nothing else in that repository was used.

Where it says "the server", that is `htmaster` (one UDP port, 27950 by default), or the same code
running on a thread of a PC that hosts a LAN lobby. "The port's own server" is that code with the
changes in `cmake/hto/`, which `cmake/deps.cmake` makes as it is built. "The port" is any of the
games' ports.

Each port builds the server with a game name and protocol number of its own
(`scalefx_add_lobby(<target> <server> <game> <protocol>)`), so one game's lobbies never mix with
another's. Below, `<game>` and `<protocol>` are those; HydroThunderOnline's are `HydroThunder` and 1.

## Overview

- **One UDP socket on each side.** A client talks to the server from one socket for everything:
  lobby commands, keepalives and the race's packets. The server tracks each member by its address
  as the server sees it (after NAT). Race packets from any other address are dropped. Lobby
  commands from another address move the member there, so a router that changes the mapping
  heals at the next keepalive.
- **Two kinds of datagram:**
  - **Control:** four `0xFF` bytes, then a line of text: a command and its words, separated by
    single spaces. Some messages add a newline and an *infostring* after it.
  - **Data:** a 20-byte envelope, then the game's own packet (at most 0x200 bytes). The server
    forwards it between the members of one lobby without reading the payload.
- **Relay only.** Every race packet goes through the server. Members never learn each other's
  addresses, and there is no hole punching. A race's latency is each member's round trip to the
  server. **The port's own server** adds opt-in direct connections: in a lobby created with
  `direct`, members who agree are told each other's addresses (`direct` and `peers`, below) and
  punch through to each other (the port's client, `platform/net_udp.c`).
- **No delivery guarantees.** The server never resends anything. Every request that matters is
  idempotent, so the client resends until it gets the answer (see each command).
- **Largest datagram:** 1400 bytes. The server reads at most 1464.

## Infostrings

`\key\value\key\value...`, as in Quake 3. Keys and values may not contain `\`. When the server
writes a value, it replaces every byte outside printable ASCII (0x20-0x7E), and every `\`, `"` and
`;`, with `_`. Integers are written in decimal. A key that's missing reads as a default (the
server's defaults are given below).

A control message's text is everything after the four `0xFF` bytes. The first line holds the
command. If there is a newline, the rest is the infostring (some replies have several lines
instead, see `getserversInfo` and `getchat`).

## Identifiers

| Name | What | Written as |
|---|---|---|
| lobby id | Chosen by the server: 100000-999999 at start, then counting up; never 0 | decimal |
| unit | A member's slot in its lobby, **0-15** | decimal |
| token | A member's secret for its lobby: 20 random bits, then the lobby's table index (12 bits); never 0 | 8 hex digits |
| nonce | Chosen by the client for each create or join, so a resent request gets the same answer | hex |
| challenge | Chosen by the client for listings; echoed back | any word, at most 32 characters echoed |

## Listing lobbies

### `getservers <game> <protocol> [full] [empty]`

The Quake 3 master query, for compatibility with tools that speak it. No reply unless `<game>` and
`<protocol>` are the server's. Full lobbies are left out
unless `full` is given. `empty` is accepted but has no effect: an empty lobby is closed at once.

Reply: control `getserversResponse`, then for each lobby `\` followed by the lobby id (4 bytes,
big-endian) and two zero bytes, and finally `\EOT` and three zero bytes. If the lobbies don't fit
one datagram, more `getserversResponse` datagrams come first, and only the last ends in `\EOT`.
The six bytes per entry are where Quake 3 puts an address and port: here they name a lobby on
this server.

### `getserversInfo <protocol> <challenge>`

The listing the client actually uses: every lobby (full ones included) with its details. No reply
if `<protocol>` isn't the server's.

Reply: one or more datagrams, each `getserversInfoResponse <challenge> <page> <last>`, then a
newline and one infostring per line, one per lobby. `<page>` counts from 0, and `<last>` is 1 on
the final page (which may be empty), 0 otherwise. Each lobby's infostring:

| Key | Value |
|---|---|
| `hostname` | The lobby's name (at most 23 characters) |
| `gamename` | `<game>` |
| `protocol` | `<protocol>` |
| `clients` | Members now |
| `sv_maxclients` | The lobby's size, 2-16 |
| `g_needpass` | 1 if it has a password |
| `delay` | The input delay for its races, in frames (1-6) |
| `direct` | 1 if the lobby allows direct connections (**the port's own server only**; missing otherwise) |
| `lobby` | The lobby id |

### `getinfo <challenge> [lobby]`

One lobby's details. No reply if there's no such lobby. A LAN lobby host (which holds one lobby)
also answers lobby 0 or no id. Reply: `infoResponse`, a newline, then `\challenge\<challenge>`
followed by the same infostring as above.

## Creating and joining

### `createLobby <nonce>`, with an infostring

| Key | Value | Server's default |
|---|---|---|
| `protocol` | Must be `<protocol>`, or the request is rejected (`protocol`) | — |
| `hostname` | The lobby's name | `LOBBY <id mod 1000>` |
| `sv_maxclients` | Size, clamped to 2-16 | 16 |
| `delay` | Input delay in frames, clamped to 1-6 | 1 |
| `verifier` | Password verifier (below), empty for none | none |
| `gopts` | Game options, any text; stored and passed on unread (sanitized, at most 191 characters) | none |
| `name` | The creator's player name (at most 15 characters) | empty |
| `direct` | 1: members who agree may connect to each other directly (`direct`, `peers`). **The port's own server only**; HydroThunderOnline's ignores it | 0 |

The creator becomes unit 0 and the lobby's owner. Reply: `createResponse <nonce>`, a newline and
the *joined* infostring:

| Key | Value |
|---|---|
| `lobby` | The lobby id |
| `unit` | This member's unit |
| `token` | This member's token |
| `hostname`, `sv_maxclients`, `delay` | As the lobby has them |
| `direct` | 1 if the lobby allows direct connections (the port's own server; missing otherwise) |
| `gopts` | As stored (only if there are any) |

Then a `members` push (below). A resend from the same address with the same nonce gets the same
reply and doesn't make a second lobby.

Rejections: `joinRejected <nonce> <reason>`, with `protocol`, `limit` (that address already has 4
lobbies), or `busy` (the server's lobby table is full: 256 by default, at most 4096).

**On a LAN lobby host** only the host PC itself (an address in 127.x) may create a lobby, and
anyone else gets `closed`. A new lobby replaces the old one: its members are sent `kicked`.

### `join <lobby> <nonce>`, then `join <lobby> <nonce> <proof>`, with an infostring

Joining takes two steps, whether or not the lobby has a password:

1. `join <lobby> <nonce>` with no proof. Reply: `challengeResponse <nonce> <salt>`, where the salt
   is 16 hex digits that the server derives from the client's address, the nonce and the lobby.
   So it's the same each time those are, and needs no state on the server.
2. `join <lobby> <nonce> <proof>`, with the infostring `\name\<player>\protocol\<protocol>`. A lobby without a
   password doesn't check the proof, but there must be one: without it, the server answers with
   the challenge again.

Reply: `joinResponse <nonce>` and the joined infostring (as for `createLobby`), then a `members`
push to every member. The new member gets the lowest free unit. A resend from the same address
with the same nonce, once in, gets the same reply.

Rejections: `joinRejected <nonce> <reason>`, with `closed` (no such lobby), `protocol`,
`password`, or `full`; and on the port's own server, `banned` (the owner removed a member from
that address: `kick`, below), before the challenge.

### Passwords

The password never leaves the client:

- verifier = SHA-256, as 64 lowercase hex digits, of the game's salt (`SCALEFX_LOBBY_SALT`, in its
  `scalefx_game.h`), a colon and the password. The creator sends it; an empty verifier means no password.
- proof = SHA-256, as lowercase hex, of the salt (16 hex digits) followed by the verifier (64 hex
  digits).

This keeps the password off the wire, but anyone who saw a creator's `createLobby` has the
verifier, which is all a joiner needs. Treat lobby passwords as a way to keep strangers out, not
as security.

## Staying in a lobby

All of these carry the member's token as their first word. A token the server doesn't know (a
lobby closed, a member timed out or removed) gets `kicked <token>`, and the client should treat
that as having left. The port's own server adds a second word for why, where it knows:
`kicked <token> removed` (the owner's `kick`, below) and `kicked <token> timeout` (dropped after
15 s without traffic: sent at the drop, and in answer to a message from any of the last 32
members dropped so). A bare `kicked` is the lobby closing, or a token it never had.

| Command | Reply | Notes |
|---|---|---|
| `keepalive <token> <seq>`, optionally with `\name\<new name>` | `keepaliveAck <seq> <members version> <last chat id>` | Every 3 seconds. A member not heard from for 15 seconds (any command or race packet counts) is removed. A changed name renames the member and pushes `members`. |
| `getmembers <token>` | `members` | Ask again when `keepaliveAck`'s version differs from the last `members` seen (a push was lost). |
| `startGame <token> <n>` | `members` pushed to everyone (when it counts) | Only the owner, and only if `<n>` is the lobby's start count plus 1. Otherwise the sender just gets `members`. So a resend never starts twice. |
| `leave <token>` | `leaveAck` | The member is removed, and `members` is pushed to those left. |
| `kick <token> <unit>` | `members` pushed to those left (when it counts) | **The port's own**, added to the fetched `lobby.c` at build time (`cmake/deps.cmake`, `cmake/hto/`): HydroThunderOnline's server doesn't have it. Only the owner, and not its own unit (0-based, as `members` numbers them). The member removed gets `kicked <its token> removed`, and its IP address can't join that lobby again while the lobby lasts (`banned`); otherwise the sender just gets `members`. Safe to resend: a unit already gone is refused. |
| `direct <token> <1\|0>` | `peers` (see below) | **The port's own**, added at build time like `kick`. 1: this member agrees to direct connections, in a lobby that allows them (otherwise it counts as 0); 0: it takes that back. A change pushes `peers` to every member who agrees; the same answer again gets the sender a fresh `peers` (the port's client resends it with every keepalive while it agrees, and its 0 likewise once it has said 1, so a lost one heals). Without it a member's address goes to nobody. |
| `say <token> <seq>`, with `\text\<line>` | `sayAck <seq>` | Chat. See below. |
| `getchat <token> <since>` | `chat log` | Chat lines after id `<since>`. See below. |

### `members`

Pushed to every member on each change (a join, a leave, a timeout, a rename, a start), and sent
to anyone who asks:

| Key | Value |
|---|---|
| `lobby`, `hostname`, `clients`, `sv_maxclients` | As above |
| `ver` | The members version: goes up on every change |
| `owner` | The unit that may start the game |
| `start` | The start count: goes up by one on each start |
| `chat` | The last chat line's id |
| `n0`..`n15` | Each member's name, keyed by unit; a missing key is a free unit |

### `peers` (the port's own server)

Sent only to a member that agreed to direct connections (`direct <token> 1`, in a lobby created
with `direct`): when it agrees or asks again, and to every member that agreed whenever one agrees or
takes it back and whenever `members` is pushed (a join, a leave, a rename, a start). The text is
`peers`, a newline, and an infostring:

| Key | Value |
|---|---|
| `ver` | The members version, as in `members` |
| `a0`..`a15` | The address (`A.B.C.D:PORT`, as the server sees it, after NAT) of each *other* member that agreed, keyed by unit; a missing key is a member that didn't, or a free unit |

A member that hasn't agreed, or took it back, is never sent this, and its address is in nobody's.
The members punch through to each other at those addresses (the server takes no part; the port's
`NK_PUNCH`, `net_udp.c`) and race straight while it works, through the relay otherwise.

**Starting a race.** The owner sends `startGame` with the start count it last saw plus 1, and
every member starts when it sees `start` go up. The lobby stays open through the race, and the
members keep sending keepalives.

**The owner.** The creator owns the lobby. When the owner leaves or times out, the member with the
lowest unit becomes the owner. When the last member goes, the lobby is closed.

### Chat

A member numbers its lines 1, 2, 3, ... and resends each with `say` until it gets `sayAck` for that
number. The server takes at most one line from a member every 250 ms. A line sent sooner isn't
acked, so the client resends it. A number the server already has is acked again but not added
twice. Lines are at most 63 characters, sanitized, and an empty line is acked and dropped.

Each line taken is pushed to every member, the sender included, as `chat push`, a newline, and
`\id\<n>\unit\<u>\name\<name>\text\<line>`. Ids count from 1 in each lobby. The lobby keeps the
last 16 lines. `keepaliveAck` and `members` carry the last id, so a client that sees a higher id
than it has asks `getchat <token> <the last id it has>`. The reply is `chat log`, then one line per
chat line (the same infostring as a push), oldest first, as many as fit one datagram. The client
asks again while it's still behind.

## Race traffic

Each race packet is an envelope and then the game's packet:

| Offset | Size | Field | Sender writes | Relay forwards |
|---|---|---|---|---|
| 0 | 4 | magic | `HTNT` (bytes `48 54 4E 54`) | unchanged |
| 4 | 1 | version | 2 | unchanged |
| 5 | 1 | unit | its own unit | **the sender's unit in the lobby** |
| 6 | 2 | sequence | for duplicate filtering by receivers | unchanged |
| 8 | 4 | nonce | a random number for this run, to recognise its own packets | unchanged |
| 12 | 4 | token | its token | **0** |
| 16 | 1 | destination | a unit, or `0xFF` for every other member | unchanged |
| 17 | 3 | padding | 0 | unchanged |
| 20 | ≤ 0x200 | the game's packet | | unchanged |

The multi-byte fields are in the machine's byte order, little-endian on every PC. That includes
the token, which goes in binary here but as hex text in lobby commands.

The server drops a data packet that is shorter than 20 bytes or longer than 20 + 0x200 bytes,
that doesn't have the magic and version 2, whose token it doesn't know, or that comes from an
address other than the member's. Otherwise it counts as a keepalive from the member and goes to
the destination unit (not back to the sender, and not to a free unit), or to every other member.
The server never answers a data packet.

HydroThunderOnline's own direct links (no lobby) use the same envelope with token 0. The port's
LAN play keeps its own header (`net_udp.c`).

## What the server leaves to the clients

- **The race itself:** the lockstep exchange, waiting for every unit's controls, resends, and
  dropping a unit. The server only forwards. The lobby's `delay` is a value it stores and hands
  out, and every member's race is expected to use it.
- **Game options (`gopts`):** an opaque string from the creator. A port that uses it defines its own
  format, with a format number.
- **Leaving a race:** a member that crashes is only noticed after 15 seconds without traffic. The
  race's own timeout has to act far sooner.

## Notes for the port's client

- **Keep the games apart.** `getservers` filters on the game name and `getserversInfo` on the
  protocol number, and `createLobby`/`join` check the protocol. Both are constants in the shared
  code, which is why each port's build sets its own. A server shared with HydroThunderOnline would
  need theirs, and a client that checks `gamename` in the listing.
- **Units.** Lobby units are 0-15, and a port's link has `SCALEFX_NET_UNITS` of them. Create
  lobbies with `sv_maxclients` at most that. The envelope's unit and
  destination are lobby units.
- **One socket.** Send lobby commands and race packets from the socket `net_udp.c` races on, so
  the server sees one address for the member.
- **Our header inside theirs.** The payload limit (0x200) leaves room for `net_udp.c`'s own header
  and the game link's largest message. The envelope's sequence and nonce duplicate fields our header
  has. Either fill them from ours, or drop ours over the relay.
- **Latency.** Everything goes through the server, so its location sets the race's delay. For
  tuning the input delay, `htmaster --delay-ms N` holds every relayed packet N ms (with a queue of
  8192; overflow is dropped, as on a congested link).
- **DNS.** Clients add `\host\<the name they used>` to their requests, so a proxy in front of
  several servers can route by name, and look a name typed without a port up as the SRV record
  `_hydrothunder._udp.<name>` first. The server itself ignores `host`.
