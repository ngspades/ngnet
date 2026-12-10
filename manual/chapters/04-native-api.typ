#import "/template.typ": *
== 3. The native API


```c
#include <ngnet/ngnet.h>

static void on_connect(void* user, conn_t* conn, uint32_t connect_data) { conn->owner = my_player_for(conn); }
static void on_receive(void* user, conn_t* conn, uint8_t channel, const uint8_t* data, size_t len) { ... }
static void on_closed(void* user, conn_t* conn) { ... }

ngnet_set("name", "My server");
ngnet_server_events_t ev = { .user = game, .connect = on_connect, .receive = on_receive, .closed = on_closed };
ngnet_server_start(32887, &ev);
for (;;) { ngnet_service(); /* ... the tick ... */ }
ngnet_server_stop();
```


`conn_send(conn, channel, data, len, reliable)`, `conn_disconnect(conn, reason, how)`, `conn_rtt`, `conn_pending` are in `ngnet/conn.h`. Everything runs on the caller's thread: HTTP (libcurl) and libdatachannel use threads of their own and only queue; their results are delivered as callbacks from `ngnet_service()`.

With `join_code` set the server also opens its room: `ngnet_room_state()` (`NGNET_ROOM_OFF`, `_OPENING`, `_OPEN`), `ngnet_join_code()`, and the log line `Room HK4M7TRW open: friends join by its code HK4M-7TRW` (INFO). The `offer` event decides who may join (bans, full): see #ch("07-master")[The master server] (#repo("docs/master.md")).

== The client


`ngnet/transport.h` is the client's one connection to a server: `transport_connect` (ENet), `transport_connect_endpoint` (WebRTC), `transport_service`, `transport_send`, `transport_disconnect`, ...

```c
/* a friend's room (browser and desktop) */
transport_connect_endpoint(&(ngnet_endpoint_t){.join_code = "hk4m 7trw", .password = pw}, 2, connect_data);
/* a listed server by WebRTC direct (browser only) */
transport_connect_endpoint(&(ngnet_endpoint_t){.address = "203.0.113.5", .webrtc_port = row.webrtc_port,
                                               .fingerprint = row.dtls_fingerprint}, 2, connect_data);
```


`ngnet_endpoint_t` also has `app` (default `ngspades`), `relays`, `ice_json` / `stun` (ICE when a room's host sends none) and `bind_address`. The desktop WebRTC transport is libdatachannel's C API with Atyha's joiner on its worker thread; it cannot do WebRTC direct (the C API cannot set its own ICE credentials) and answers `NGNET_ERR_BAD_ENDPOINT`. The browser one is `src/transport_web.c` with `web/ngnet_web.js` and Atyha's browser bundle `web/atyha.global.js` (npm `atyha@0.2.0`, the global `Atyha`): link with `--js-library web/ngnet_web.js --pre-js web/atyha.global.js`, or load `atyha.global.js` with a `<script>` before the program. Errors are codes (`transport_error_code()`: a room adds `NGNET_ERR_WRONG_PASSWORD`, `NGNET_ERR_NO_RELAY`, `NGNET_ERR_CODE_NOT_FOUND`, `NGNET_ERR_SERVER_REFUSED` with the host's words) with an English default text (`transport_error()`), and an optional `ngnet_set_tr()` hook translates them. `ngnet/masterlist.h` reads `/serverlist.json` from the masters the program names, each row remembering which master listed it; `ngnet_list_parse` needs no network (a browser feeds it its own `fetch`).
