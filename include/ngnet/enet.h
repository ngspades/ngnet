/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_ENET_H
#define NGNET_ENET_H

/*
 * ngnet's ENet shim: a game server that already speaks ENet gets browser
 * players (WebRTC) and a place on the master server list with no change to
 * its code:
 *
 *     cc -include ngnet/enet.h -DNGNET_ENET_HEADER='<enet/enet.h>' ... -lngnet ...
 *
 * `-include` makes every translation unit see ENet's header first and then the
 * macros below, which send the ENet calls a server makes to ngnet_* wrappers
 * with the same signatures. The wrappers do what ENet does and a little more:
 *
 *  - enet_host_create(address != NULL, ...): the game's own host. The library
 *    attaches to it: WebRTC for browsers on its own UDP port, an Ed25519 signed
 *    announce to the master server(s), the HELLOINFO answer. A host created
 *    with a NULL address (a client, or the 0.75 master list's own host) is passed through untouched.
 *  - a browser is an ENetPeer of its own (allocated by the library, outside
 *    host->peers), state CONNECTED, address = the browser's IP, roundTripTime
 *    kept updated, `data` free for the program. enet_host_service() returns
 *    its CONNECT (event.data = the browser's connect data), RECEIVE (a real
 *    ENetPacket, destroyed with enet_packet_destroy) and DISCONNECT events
 *    as ENet's own, and enet_peer_send / enet_host_broadcast reach it.
 *  - when a pass-through host sends the classic 0.75 master announce, the
 *    library reads it and announces the same name, mode, map and player count.
 *
 * Select the ENet header with NGNET_ENET_HEADER (default <enet/enet.h>; define
 * NGNET_ENET6 for SirLynix/enet6, whose enet_host_create takes an address type).
 */

#ifndef NGNET_ENET_HEADER
#ifdef NGNET_ENET6
#define NGNET_ENET_HEADER <enet6/enet.h>
#else
#define NGNET_ENET_HEADER <enet/enet.h>
#endif
#endif
#include NGNET_ENET_HEADER

#include "ngnet/ngnet.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef NGNET_ENET6
ENetHost* ngnet_host_create(ENetAddressType type, const ENetAddress* address, size_t peerCount, size_t channelLimit,
                            enet_uint32 incomingBandwidth, enet_uint32 outgoingBandwidth);
#else
ENetHost* ngnet_host_create(const ENetAddress* address, size_t peerCount, size_t channelLimit,
                            enet_uint32 incomingBandwidth, enet_uint32 outgoingBandwidth);
#endif
void      ngnet_host_destroy(ENetHost* host);
int       ngnet_host_service(ENetHost* host, ENetEvent* event, enet_uint32 timeout);
int       ngnet_host_check_events(ENetHost* host, ENetEvent* event);
void      ngnet_host_broadcast(ENetHost* host, enet_uint8 channelID, ENetPacket* packet);
void      ngnet_host_flush(ENetHost* host);
ENetPeer* ngnet_host_connect(ENetHost* host, const ENetAddress* address, size_t channelCount, enet_uint32 data);
int       ngnet_peer_send(ENetPeer* peer, enet_uint8 channelID, ENetPacket* packet);
void      ngnet_peer_disconnect(ENetPeer* peer, enet_uint32 data);
void      ngnet_peer_disconnect_now(ENetPeer* peer, enet_uint32 data);
void      ngnet_peer_disconnect_later(ENetPeer* peer, enet_uint32 data);
void      ngnet_peer_reset(ENetPeer* peer);
void      ngnet_peer_timeout(ENetPeer* peer, enet_uint32 timeoutLimit, enet_uint32 timeoutMinimum,
                             enet_uint32 timeoutMaximum);
void      ngnet_peer_ping(ENetPeer* peer);
void      ngnet_peer_ping_interval(ENetPeer* peer, enet_uint32 pingInterval);
void      ngnet_peer_throttle_configure(ENetPeer* peer, enet_uint32 interval, enet_uint32 acceleration,
                                        enet_uint32 deceleration);

/* explicit attach, for a host the shim did not see being created (a program
   that makes its host before this header is included, or one that wants the
   browsers on a host made with a NULL address). 0 on success */
int  ngnet_attach(ENetHost* host);
void ngnet_detach(ENetHost* host);
/* 1 when peer is a browser (a peer the library made) */
int ngnet_peer_is_browser(const ENetPeer* peer);
/* the library's UDP intercept (answers HELLOINFO); a program that installs
   its own host->intercept can call this first and return its result */
int ngnet_intercept(ENetHost* host, ENetEvent* event);

#ifdef __cplusplus
}
#endif

#ifndef NGNET_NO_ENET_MACROS
#define enet_host_create          ngnet_host_create
#define enet_host_destroy         ngnet_host_destroy
#define enet_host_service         ngnet_host_service
#define enet_host_check_events    ngnet_host_check_events
#define enet_host_broadcast       ngnet_host_broadcast
#define enet_host_flush           ngnet_host_flush
#define enet_host_connect         ngnet_host_connect
#define enet_peer_send            ngnet_peer_send
#define enet_peer_disconnect      ngnet_peer_disconnect
#define enet_peer_disconnect_now  ngnet_peer_disconnect_now
#define enet_peer_disconnect_later ngnet_peer_disconnect_later
#define enet_peer_reset           ngnet_peer_reset
#define enet_peer_timeout         ngnet_peer_timeout
#define enet_peer_ping            ngnet_peer_ping
#define enet_peer_ping_interval   ngnet_peer_ping_interval
#define enet_peer_throttle_configure ngnet_peer_throttle_configure
#endif

#endif
