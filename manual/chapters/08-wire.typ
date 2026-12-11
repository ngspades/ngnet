#import "/template.typ": *

What a DataChannel client (a browser, or the desktop client's libdatachannel) and ngnet's server transport say to each other. It is the game server's existing contract, unchanged, so browsers already deployed keep working.

== Signalling


The master carries none. There are two ways in, and no trickle ICE in either:

*WebRTC direct* (a listed server; browsers, `ngnet_rtc_direct` in `web/ngnet_web.js`; the way libp2p's webrtc-direct works). Nothing is sent before ICE. The client sets its offer's `ice-ufrag` and `ice-pwd` to one random string `R` (32 letters and digits) and builds the server's answer itself from the row: `a=ice-lite`, the same `R`, one host candidate `<address> <webrtc_port>`, `a=fingerprint:<dtls_fingerprint>`, `a=setup:passive`, the offer's `a=mid`. Its first STUN request (USERNAME `R:R`) reaches the server's ICE UDP mux, which makes the peer then: an offer of the client's ufrag and password, its address as the one candidate, `setup:active`, answered with the same `R` (`rtcw_direct_listen`, `rtcw_peer_create_direct`). The server does not check the client's DTLS certificate (anyone may join a public server); the client checks the server's against the row's fingerprint. The `offer` callback decides (bans, full) with the client's address at that first request; a refused request goes unanswered and the client gives up ("no response"). One address may have 4 peers joining at once. The desktop client cannot join this way (libdatachannel's C API cannot set its own ICE credentials).

*A room by its join code* (a friend's match; browsers and desktop). Atyha (`deps/atyha`, spec `spec/atyha-v1.md`) carries one complete offer and one complete answer through public Nostr relays: the client waits until its gathering is complete (at most 5 s), the host answers through the room. The code and the room's password authenticate both sides (CPace); the host's ICE servers come with its reply. The joiner's errors map to `NGNET_ERR_BAD_CODE` (`bad_code`), `NGNET_ERR_NO_RELAY` (`no_relay`), `NGNET_ERR_CODE_NOT_FOUND` (`no_room`), `NGNET_ERR_WRONG_PASSWORD` (`wrong_password`), `NGNET_ERR_SERVER_REFUSED` with the host's reason (`rejected`), `NGNET_ERR_NO_ANSWER` (`no_answer`).

== One UDP port


The server uses libdatachannel with libjuice and the *ICE UDP mux*: every peer shares one UDP port (`webrtc_port`, default game port + 1), so a firewall needs one rule. STUN and TURN servers come from `stun`, `turn`, `turn_username`, `turn_credential`; the same list is published in the server's row (`ice_servers`) so the client uses the same ones. The server's DTLS certificate is made in memory at every start, or once and kept in `cert_file` when set, and its fingerprint is published in the row (`dtls_fingerprint`).

== DataChannels


The client opens two DataChannels *before* its offer:

#wide-table((auto, auto, 1fr,),
  table.header([*label*], [*options*], [*ENet equivalent*]),
  [`reliable`], [defaults (ordered, reliable)], [channel 0, reliable],
  [`unreliable`], [`ordered: false, maxRetransmits: 0`], [channel 1, unreliable],
)


Any other label is closed by the server. A binary message is one game packet (the bytes ENet would carry, one per message). The contract promises messages of at most 16 KB; larger ones are sent anyway and logged (`EVT webrtc action=too_big`). A client should not queue unreliable packets behind a slow link (the game client drops them when more than 64 KB are buffered).

== Control lines (text messages)


#wide-table((auto, auto, 1fr,),
  table.header([*direction*], [*message*], [*meaning*]),
  [client to server], [`connect <n>` on `reliable`], [once both channels are open and before any game packet; `n` is the opaque `uint32` connect data (decimal). The server hands it to the program as ENet's connect data (`ngnet_server_events.connect`, or `ENET_EVENT_TYPE_CONNECT` `event.data` in the shim). A game packet before it is dropped.],
  [client to server], [`disconnect <reason>`], [the client leaves; the slot is freed now],
  [server to client], [`disconnect <reason>`], [the server hangs up (ENet's disconnect data); sent before closing, the server waits up to 2 s for it to be delivered (`CONN_CLOSE` / `CONN_CLOSE_LATER`)],
)


Unknown text lines are ignored (a newer peer's line is no reason to hang up). A channel or the connection closing without a `disconnect` is a timeout (reason 0).

== Timings


#wide-table((auto, 1fr,),
  table.header([**], [**]),
  [answer a room's offer], [8 s],
  [from the answer to `connect <n>`], [20 s, else the peer is dropped (`why=no_connect`)],
  [goodbye flush], [2 s],
  [offers or peers waiting for `connect`], [at most 32],
)


== Events (`ngnet_set_event`)


`EVT webrtc action=offer|direct|answer|channel|connected|refused|closing|closed|text_ignored|too_big ...` and `EVT room action=start|open|offer|unreached|log ...`: structured lines for tests and logs, delivered to the hook, never required. This wire carries the game's packets, whose meaning is the protocol's (#link(u-protocol)[ngspades.github.io/protocol]); the room half of it is Atyha's (#link(u-atyha)[ngspades.github.io/atyha]). The note in this repository is #repo("docs/wire.md").
