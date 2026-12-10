#import "/template.typ": *
== Example: LSD


LSD (pyspades derived, POSIX Makefile, Lua config) gets browser players and a signed listing with:

```diff
--- a/Makefile
+++ b/Makefile
-PKGCONF_MODULES=luajit libenet libisal
+PKGCONF_MODULES=luajit libenet libisal ngnet
 ...
-CPPFLAGS=`pkg-config --cflags $(PKGCONF_MODULES)` $(OPTS)
+CPPFLAGS=`pkg-config --cflags $(PKGCONF_MODULES)` -include ngnet/enet.h $(OPTS)
```


(`LIBS` already takes `pkg-config --libs $(PKGCONF_MODULES)`, which brings Atyha, libsecp256k1 and libsodium along; without pkg-config: `LDLIBS += -lngnet -latyha_libdatachannel -latyha -lsecp256k1 -ldatachannel -ljuice -lusrsctp -lstdc++ -lcurl -lsodium -lcrypto`, and `CFLAGS += -include ngnet/enet.h`.)

```diff
--- a/src/lua.c
+++ b/src/lua.c
 #include <lualib.h>
+#include <ngnet/lua.h>
 ...
 	luaL_openlibs(l);
+	ngnet_lua_open(l);
```


The shim does nothing until the operator opts in, in `config.lua`:

```lua
ngnet_set("webrtc", "1")                                   -- the opt-in: browsers, signed announce
ngnet_set("master", "https://master.shootanddestroy.obex.pw")
ngnet_set("webrtc_port", 32888)
```


or with no file change at all: `NGNET_WEBRTC=1 ./server`. Everything else is the environment's too, so the program's code never changes: browsers join the listed server by WebRTC direct as soon as WebRTC is on, and a match joined by a room code (no port forwarded) is `NGNET_WEBRTC=1 NGNET_JOIN_CODE=HK4M-7TRW NGNET_JOIN_PASSWORD=123 ./server` (`NGNET_UNLISTED=1` keeps it off the master's list, `NGNET_RELAYS` picks the relays). Every `ngnet_set` key has its `NGNET_<KEY>` variable. Without it the server runs as before (one thread, its own sockets, its classic announce only). Then: its `enet_host_create(addr, ...)` becomes the attached game host, its masterlist host (created with `NULL`) is sniffed for the name, mode, map and player count, its `peer->data`, `peer->address`, `peer->roundTripTime`, `peer->lastReceiveTime`/`lastSendTime`, the peer's (empty) command lists, `enet_peer_send`, `enet_host_broadcast`, `enet_peer_disconnect(_now)` and `enet_peer_reset` calls work on browser peers as on UDP ones. LSD installs its own `host->intercept` (it answers `HELLO` and `HELLOLAN`), so it keeps it; to answer the master's `HELLOINFO` probe as well, end its intercept with `return ngnet_intercept(host, event);` (the master falls back to probing over ENet when HELLOINFO is not answered). The whole of LSD was built against the shim and run on macOS with a local master: idle without the opt-in, and with `NGNET_WEBRTC=1` a real WebRTC client joined with connect data 3 and received the map. *LSD on Linux.* Add `-D_GNU_SOURCE` next to `-include ngnet/enet.h` (the forced include pulls in system headers before LSD's files set their feature macros, and glibc then hides `clock_gettime`, `O_CLOEXEC`, `getopt`; macOS does not need it). LSD's sandbox can stay on: the library starts threads, never processes, so a seccomp filter needs `clone` with `CLONE_THREAD | CLONE_VM` in its flags (keep fork, vfork and `posix_spawn` out; let `clone3` fail with `ENOSYS`, glibc falls back to `clone`), `prctl(PR_SET_NAME)`, `exit`, `madvise`, `nanosleep`, `clock_nanosleep`, `sched_yield`, `sched_getaffinity`, `gettid`, `set_robust_list`, `rseq`, `pipe2`, `eventfd2`, `socketpair`, `getsockopt`, `shutdown` and `epoll_pwait`, and Landlock read access to `/etc/ssl/` (the CA bundle, for the HTTPS announce). The key and certificate files are created 0600 by `open` itself: no `chmod` call. (Measured on a live LSD with seccomp, Landlock and `no_new_privs` on, 100 bots and a browser in slot 35.)
