#import "/template.typ": *

A generic network layer for Ace of Spades style games and servers, in C.

- *ENet* for native UDP players (classic ENet 1.3 or #link("https://github.com/SirLynix/enet6")[enet6]).
- *WebRTC DataChannels* for browser players (libdatachannel, one UDP port). A browser joins a listed server by *WebRTC direct*: it builds the server's answer from the list row (address, `webrtc_port`, `dtls_fingerprint`), so nothing is signalled.
- *Rooms by join code* (#link("https://github.com/ngspades/atyha")[Atyha], the `deps/atyha` submodule): a friend types the match's code (`HK4M-7TRW`, optionally a password) and joins through public Nostr relays, with no forwarded port and no server of ours in between. Browsers and the desktop client join; the server hosts the room.
- The client of a *master server*, a list only: signed announce, `/serverlist.json`.


It carries bytes. It has no game types and no protocol knowledge: the `uint32` \*connect data\* is opaque (it is ENet's connect data, or the `n` of the DataChannel's `connect <n>` line), the list of masters is passed in by the program, and nothing is allow-listed. It is written so that third-party servers such as #link("06-lsd.html")[LSD] and SpadesX can use it with a handful of changed lines.

Licence: MIT (until 2026-11-30 it was GPL-3.0-or-later; every line is the project's own, and the one file that carried code moved from the game, `src/transport_enet.c`, was rewritten). GPL programs (LSD, SpadesX, piqueserver) use it as before.

The public headers in #repo("include/ngnet/") are the whole surface: `enet.h` (the shim), `lua.h` (the Lua binding), `ngnet.h` (the native server API and configuration), `conn.h`, `host.h` (log and event hooks), `transport.h` (the client), `masterlist.h` (reading the server list) and `p2p.h` (join codes). The implementations behind them are in #repo("src/"), the browser transport in #repo("web/ngnet_web.js"), and Atyha's C library — the rooms — in the `deps/atyha` submodule (#link(u-atyha-repo)[ngspades/atyha], documented at #link(u-atyha)[ngspades.github.io/atyha]).

== Three ways to use it


#wide-table((auto, auto, 1fr,),
  table.header([*Level*], [*For*], [*What you write*]),
  [*ENet shim* (`ngnet/enet.h`)], [a server that already speaks ENet], [nothing in the code: compile with `-include ngnet/enet.h`],
  [*Lua binding* (`ngnet/lua.h`)], [a server with an embedded Lua config], [`#include <ngnet/lua.h>` and one `ngnet_lua_open(L)`],
  [*Native API* (`ngnet/ngnet.h`)], [a new game or a server that wants full control], [`ngnet_server_start(port, &events)`, `ngnet_service()` every tick],
)
