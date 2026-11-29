/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* The library's own sources call the real ENet: this undoes the shim's macros
   (a program compiled with -include ngnet/enet.h may compile them too). */
#ifndef NGNET_ENET_REAL_H
#define NGNET_ENET_REAL_H
#include "ngnet/enet.h"
#undef enet_host_create
#undef enet_host_destroy
#undef enet_host_service
#undef enet_host_check_events
#undef enet_host_broadcast
#undef enet_host_flush
#undef enet_host_connect
#undef enet_peer_send
#undef enet_peer_disconnect
#undef enet_peer_disconnect_now
#undef enet_peer_disconnect_later
#undef enet_peer_reset
#undef enet_peer_timeout
#undef enet_peer_ping
#endif
