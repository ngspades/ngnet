/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* ENet, the transport of every native client: the calls a game made itself
   before the transport layer, unchanged. Works with classic ENet 1.3 and with
   enet6 (define NGNET_ENET6). */

#ifndef __EMSCRIPTEN__

#include <stdio.h>
#include <string.h>

#include "enet_real.h"
#include "ngnet/host.h"
#include "ngnet/transport.h"

static ENetHost* client;
static ENetPeer* peer;
static ngnet_error_code_t last_error;

static void client_create(void)
{
#ifdef NGNET_ENET6
    client = enet_host_create(ENET_ADDRESS_TYPE_ANY, NULL, 1, NGNET_CHANNELS, 0, 0);
#else
    client = enet_host_create(NULL, 1, NGNET_CHANNELS, 0, 0);
#endif
    if (client != NULL) {
        enet_host_compress_with_range_coder(client);
    }
}

static void tc_enet_init(void)
{
    enet_initialize();
    client_create();
}

static int resolve(const char* host, ENetAddress* address)
{
    char name[256];
    snprintf(name, sizeof name, "%s", host);
    size_t n = strlen(name);
    if (n > 1 && name[0] == '[' && name[n - 1] == ']') { /* an IPv6 address in brackets */
        memmove(name, name + 1, n - 2);
        name[n - 2] = '\0';
    }
#ifdef NGNET_ENET6
    return enet_address_set_host(address, ENET_ADDRESS_TYPE_ANY, name) == 0;
#else
    return enet_address_set_host(address, name) == 0;
#endif
}

static int tc_enet_connect(const char* host, int port, int channels, uint32_t connect_data)
{
    last_error = NGNET_ERR_NONE;
    /* the host is kept for the client's life and reused by every connect; only the peer is reset */
    if (client == NULL) {
        client_create();
    }
    if (client == NULL) {
        return -1;
    }
    if (peer != NULL) {
        enet_peer_reset(peer);
        peer = NULL;
    }
    ENetAddress address;
    memset(&address, 0, sizeof address);
    if (!resolve(host, &address)) {
        ngnet_warn("Could not resolve %s", host);
        last_error = NGNET_ERR_RESOLVE;
        return -1;
    }
    address.port = (enet_uint16) port;
    ngnet_event("net", "action=resolve host=%s", host);
    peer = enet_host_connect(client, &address, (size_t) channels, connect_data);
    return peer != NULL;
}

static int tc_enet_service(struct transport_event* event, int timeout_ms)
{
    ENetEvent e;
    memset(event, 0, sizeof *event);
    if (client == NULL || enet_host_service(client, &e, (enet_uint32) timeout_ms) <= 0) {
        return 0;
    }
    switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: event->type = TRANSPORT_EVENT_CONNECT; break;
        case ENET_EVENT_TYPE_RECEIVE:
            event->type   = TRANSPORT_EVENT_RECEIVE;
            event->data   = e.packet->data;
            event->length = e.packet->dataLength;
            event->owned  = e.packet;
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
#ifdef NGNET_ENET6
        case ENET_EVENT_TYPE_DISCONNECT_TIMEOUT:
#endif
            event->type   = TRANSPORT_EVENT_DISCONNECT;
            event->reason = e.data;
            e.peer->data  = NULL;
            if (e.peer == peer) {
                peer = NULL; /* ENet has freed the peer */
            }
            break;
        default: event->type = TRANSPORT_EVENT_NONE; break;
    }
    return 1;
}

static void tc_enet_event_done(struct transport_event* event)
{
    if (event->owned) {
        enet_packet_destroy(event->owned);
    }
    event->owned = NULL;
}

static void tc_enet_send(int channel, const void* data, size_t length, int reliable)
{
    if (peer != NULL) {
        ENetPacket* packet = enet_packet_create(data, length, reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if (packet != NULL && enet_peer_send(peer, (enet_uint8) channel, packet) != 0) {
            enet_packet_destroy(packet);
        }
    }
}

static int tc_enet_channels(void) { return peer ? (int) peer->channelCount : 0; }
static unsigned int tc_enet_rtt(void) { return peer ? peer->roundTripTime : 0; }
static int tc_enet_active(void) { return peer != NULL; }

static void tc_enet_disconnect(uint32_t reason)
{
    if (peer != NULL) {
        enet_peer_disconnect(peer, reason);
    }
}

static void tc_enet_disconnect_now(uint32_t reason)
{
    if (peer != NULL) {
        enet_peer_disconnect_now(peer, reason);
    }
}

static void tc_enet_reset(void)
{
    if (peer != NULL) {
        enet_peer_reset(peer);
    }
    peer = NULL;
}

static ngnet_error_code_t tc_enet_error_code(void) { return last_error; }
static const char* tc_enet_error_detail(void) { return ""; }

int transport_enet_peer(char* out, size_t size, int* local)
{
    if (peer == NULL) {
        return 0;
    }
    enet_address_get_host_ip(&peer->address, out, size);
    unsigned a = 0, b = 0;
    *local = 0;
    if (sscanf(out, "%u.%u.", &a, &b) == 2) {
        *local = a == 10 || a == 127 || (a == 172 && (b & 0xF0) == 16) || (a == 192 && b == 168) || (a == 169 && b == 254);
    } else if (!strcmp(out, "::1")) {
        *local = 1;
    }
    return 1;
}

const struct transport_impl transport_enet_impl = {
    .init = tc_enet_init,
    .connect = tc_enet_connect,
    .connect_endpoint = NULL,
    .service = tc_enet_service,
    .event_done = tc_enet_event_done,
    .send = tc_enet_send,
    .channels = tc_enet_channels,
    .rtt = tc_enet_rtt,
    .active = tc_enet_active,
    .disconnect = tc_enet_disconnect,
    .disconnect_now = tc_enet_disconnect_now,
    .reset = tc_enet_reset,
    .error_code = tc_enet_error_code,
    .error_detail = tc_enet_error_detail,
};

#endif
