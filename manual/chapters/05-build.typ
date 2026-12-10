#import "/template.typ": *
== Build

Everything is configured in #repo("CMakeLists.txt") (with #repo("ngnet.cmake") for projects that compile the sources themselves); the manual site and this manual build the same way the library does.


```sh
git submodule update --init  # deps/atyha
make                        # build/libngnet.a (+ libdatachannel and libsecp256k1, fetched the first time)
make install PREFIX=/usr/local
make test                   # ctest
```


or CMake directly:

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```


Options: `NGNET_WEBRTC` (libdatachannel, Atyha), `NGNET_MASTER` (libcurl, OpenSSL), `NGNET_SHIM`, `NGNET_CLIENT`, `NGNET_TESTS`, `NGNET_ENET_HEADER` (`enet/enet.h` or `enet6/enet.h`; with `NGNET_ENET_INCLUDE_DIR` and `NGNET_ENET_LIBRARY` when ENet is not found by pkg-config), `NGNET_FETCH_LIBDATACHANNEL`.

libdatachannel is found with `find_package(LibDataChannel)`, otherwise fetched (v0.24.6, as the game server does) with its WebSocket client on (`NO_WEBSOCKET OFF`: Atyha's relays; an installed libdatachannel must have it too); offline builds set `FETCHCONTENT_SOURCE_DIR_LIBDATACHANNEL` to a checkout with its submodules. With `NGNET_WEBRTC` (the default) Atyha's C library is built from `deps/atyha/c` (`git submodule update --init`); it needs *libsodium* (`brew install libsodium`, `apt install libsodium-dev`, or `-DSODIUM_ROOT=...`) and fetches bitcoin-core/libsecp256k1 v0.8.0. A build with `NGNET_WEBRTC=OFF`, and the Emscripten (browser) build of `ngnet.cmake`, need neither. Needs OpenSSL (Ed25519, DTLS certificate, the relays' TLS), libcurl, a C11 and a C++17 compiler (libdatachannel's face is C++), POSIX threads and sockets (Linux, macOS; not Windows yet).

A project that compiles sources itself includes `ngnet.cmake` and uses `NGNET_SOURCES`, `NGNET_INCLUDE_DIR`, `NGNET_DEFINITIONS`, `NGNET_LIBRARIES` (and `NGNET_BROWSER_JS`, `NGNET_BROWSER_ATYHA_JS` for Emscripten). A POSIX make project links `-lngnet -latyha_libdatachannel -latyha -lsecp256k1 -ldatachannel -ljuice -lusrsctp -lstdc++ -lsodium -lcurl -lcrypto -lpthread` (`pkg-config --libs ngnet` gives it; `make install` installs Atyha's archives next to `libngnet.a`).

== The master server's allow list


If the master runs with `-keys` (an allow list of server keys), the key must be listed, so set a `key_file` (a key in memory changes at every start). The key is printed in the log at start (`Announcing to ... (key <base64>)`); `ngnet_public_key()` returns it. Keep `ngnet.key` between restarts: it is the server's identity on the list. Locally, the master refuses private addresses unless it runs with `MASTER_ALLOW_PRIVATE_IPS=1`.
