#import "/template.typ": *

The master's own documentation is the contract (signed envelope, endpoints, errors): #link(u-master)[github.com/ngspades/master-server]. This is what ngnet does with it, and what a program can influence. The master is a *list only*: it carries no WebRTC signalling. A browser joins a listed server by WebRTC direct from the row alone (#ch("08-wire")[The browser wire]), and a friend joins a match by its join code through the match's room on public relays (Atyha, below): neither asks the master anything. The note in this repository is #repo("docs/master.md").

== Identity and signing


The server's Ed25519 key lives in memory by default: a new one, so a new row id, at every start (the old row is dropped within 90 s, or at once by the `leave` on shutdown). With `key_file` set it is made once and kept there as PEM (mode 0600); a file that cannot be written leaves the key in memory with a warning. Its public key (base64) is the server's identity: the `id` of its row is the first 16 hex digits of the key's SHA-256, so the same key keeps the same row across restarts and addresses. Every call is `{"key": "<b64 public key>", "body": "<JSON text>", "sig": "<b64 Ed25519 signature of body>"}`; the body gets `"time"` (Unix ms, strictly increasing so two calls in the same millisecond are never a replay). OpenSSL only.

If the master runs with `-keys`, the server's key has to be on its allow list (the key is in the log at start and from `ngnet_public_key()`).

== Calls


#wide-table((auto, 1fr,),
  table.header([*call*], [*when*]),
  [`POST /v1/announce` `announce`], [at start, every 30 s, and when name, map, mode, protocol or the player counts change (at most every 5 s), *once over IPv4 and once over IPv6* (`CURLOPT_IPRESOLVE`; a master given by IPv4 literal is announced to over IPv4 only)],
  [`POST /v1/announce` `leave`], [on `ngnet_server_stop()` / `enet_host_destroy` (waits up to 3 s)],
)


Several masters (`ngnet_set("master", ...)` repeated) are independent: each has its own announce. The long poll (`/v1/poll`) and `/v1/answer` of earlier versions are gone. All calls run on worker threads (libcurl) and never block the caller's tick.

== The announce body


`name` (clipped to 64 bytes), `port` (the game's UDP port), `map` (32), `mode` (16) — clipped on a UTF-8 boundary, because the master refuses longer values — `protocol` (any `[0-9A-Za-z._-]{1,16}`; other characters become `_`; omitted when unknown so the master's default applies), `players_current`, `players_max` (0 to 255), `country`, `webrtc_port` and `dtls_fingerprint` (what a browser's WebRTC direct join needs; the master publishes both in the row), `ice_servers` (from `stun`, `turn`; at most 8), `info` (the HELLOINFO JSON: `ngnet_set_info(info_json)` or a small one built from the fields). The join code is never sent. The master lists the request's source address, never one in the body.

The answer's connect token key (`token_key`) and `identifier` are read.

`ngnet_set("unlisted", "1")`: the server is never announced (a private match; its friends join by its code).

== Reachability probe


The master probes the announced UDP port (HELLOINFO, and over ENet in parallel on current masters). The shim answers HELLOINFO from the intercept; a program with its own intercept can end it with `ngnet_intercept(host, event)`. For local tests run the master with `-probe=false` and `MASTER_ALLOW_PRIVATE_IPS=1`.

== Join codes: the match's room (Atyha)


`ngnet_set("join_code", "HK4M-7TRW")` opens the match's *room* on public Nostr relays with #link("https://github.com/ngspades/atyha")[Atyha] (the `deps/atyha` submodule): a friend who types the code joins with no forwarded port and no server of ours in between. A code is eight symbols of `ABCDEFHJKMNPRTUVWXYZ34579` (none a reader could mistake), shown `XXXX - XXXX`; `p2p_code_generate()` makes one, `p2p_code_norm()` reads a pasted one (`hk4m 7trw`, `ngspades://HK4M-7TRW/`). Atyha's spec (in the submodule at `deps/atyha/spec/atyha-v1.md`, published as #link("https://github.com/ngspades/atyha/blob/main/spec/atyha-v1.md")[`spec/atyha-v1.md`] in #link(u-atyha-repo)[ngspades/atyha] and at #link(u-atyha)[ngspades.github.io/atyha]) is the contract.

#wide-table((auto, 1fr,),
  table.header([*key*], [**]),
  [`join_code`], [the room's code (any pasted form)],
  [`join_password` (`NGNET_JOIN_PASSWORD`)], [the room's password; `""` none. CPace: the relays learn nothing they could join with],
  [`room_app`], [Atyha's application id, default `ngspades` (`NGNET_ROOM_APP`): a room of another game never answers ours],
  [`relays`], [`wss://` URLs separated by spaces; default Atyha's own list],
)


The room needs WebRTC. It starts with `ngnet_server_start`, is polled by `ngnet_service` and closes with `ngnet_server_stop`. A friend's offer comes through the room with no address: the `offer` callback is called with `ip ""` (its reason, "server full", goes back to the friend), and again with the address ICE found when the friend sends `connect` (bans; a refusal then closes it). `ngnet_room_state()` says off, opening or open, and the log says

Room HK4M7TRW: opening on the public relays (with a password) Room HK4M7TRW open: friends join by its code HK4M-7TRW Room HK4M7TRW closed: \<why\>

(a game may read `Room <CODE> open` from a listen server's log). `ngnet_join_code()` is the canonical code. The join code has nothing to do with the master: a server with a code is still announced unless `unlisted` is `1`.

The client side is `transport_connect_endpoint` with `.join_code` and `.password` (README, "The client").

== Connect tokens


The master's `POST /v1/token` certificates (a game's anti flood step) are checked with `ngnet_master_token_check(nonce, cert, sig)` against this server's key and the token key from the announce answers; `ngnet_master_token_trusted(120)` says the key was heard recently (a master that is down must not lock players out). Whether to ask for tokens is the game's policy.

== The server list (client)


`GET <master>/serverlist.json`: `ngnet_list_fetch`, or `ngnet_list_start` / `ngnet_list_poll` for several masters without blocking, or `ngnet_list_parse` for a body you fetched yourself. Rows keep the classic file's ten columns and `id`, `key`, `webrtc`, `webrtc_port`, `identifier6`, `dtls_fingerprint`, `info`, `ice_servers`; each row's `master` is the master that listed it. A browser joins a row by WebRTC direct with `ngnet_endpoint_t.address` (the identifier's host), `.webrtc_port` and `.fingerprint` (`dtls_fingerprint`). A classic 0.75 list URL (a path ending in `.json`) is read as it is.

== The classic announce


A pass-through host that announces to a classic 0.75 master keeps doing it (the shim passes it through): the master takes that ENet announce too. The library additionally sniffs it and sends its own signed announce for the same server, protocol `0.75`; the master hides the classic row when a signed row has the same ip and port.
