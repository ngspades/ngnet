#import "/template.typ": *
== Layout

The repository at a glance; the same map, shorter, is the
#repo("README.md#layout")[Layout section of the README].


```
include/ngnet/   ngnet.h (server API, configuration)  enet.h (shim)  lua.h  conn.h  host.h (log/event hooks)
                 transport.h (client)  masterlist.h  p2p.h (join codes)
src/             the library; internal.h is private
web/ngnet_web.js the browser transport (Emscripten --js-library)
web/atyha.global.js  Atyha's browser bundle (npm atyha@0.2.0, MIT): the global Atyha (--pre-js)
deps/atyha/      Atyha (submodule): rooms by join code, its C library in c/
tests/           ctest suite (docs in tests/CMakeLists.txt)
```


== Tests


`ctest` runs: `test_core` (configuration and environment, JSON, the signed envelope verified with OpenSSL, the classic announce parser, the list reader, the join code rule against Atyha's own reader), `test_shim` (the shim, compiled with `-include ngnet/enet.h`, with a native ENet client and simulated browsers), `test_hello` (HELLOINFO intercept and the zero-config sniffer), `test_lua`, `test_room` (a server's room joined by the desktop client through Atyha's in-memory hub, real WebRTC: right and wrong password, a refusal, a code nobody hosts), `test_direct` (a libdatachannel peer doing what a browser's WebRTC direct join does: no signalling, a refusal, a wrong fingerprint), `test_room_live` (`test_room` over the public Nostr relays; skipped unless `NGNET_LIVE_RELAYS=1`) and, when the master server is available (`NGNET_MASTER_BIN`, a built binary, or `NGNET_MASTER_DIR`, its checkout and Go), `test_e2e` (a real master, real signed announces, the row's `webrtc_port` and `dtls_fingerprint`, `unlisted`) and `test_e2e_shim` (the zero-config shim listed, and a friend joining its room). They bind ICE to `127.0.0.1` (`bind`), so they work without a LAN.
