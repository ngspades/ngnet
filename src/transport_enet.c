/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The native client's ENet transport (transport.h): one ENet host for the
   client's whole life, at most one server peer at a time. Classic ENet 1.3,
   or enet6 when NGNET_ENET6 is defined (its calls take an address type). */

#ifndef __EMSCRIPTEN__

#include <stdio.h>
#include <string.h>

#include "enet_real.h"
#include "ngnet/host.h"
#include "ngnet/transport.h"

static struct
{
    ENetHost*          host;  /* the client's socket, made once */
    ENetPeer*          server; /* the connection, NULL when there is none */
    ngnet_error_code_t error;
} E;

/* one outgoing peer, every channel the protocols use, no bandwidth caps;
   the range coder is what every Ace of Spades server expects */
static int ct_host_ready(void)
{
    if (E.host != NULL) {
        return 1;
    }
#ifdef NGNET_ENET6
    E.host = enet_host_create(ENET_ADDRESS_TYPE_ANY, NULL, 1, NGNET_CHANNELS, 0, 0);
#else
    E.host = enet_host_create(NULL, 1, NGNET_CHANNELS, 0, 0);
#endif
    if (E.host == NULL) {
        ngnet_error("ENet: no client host");
        return 0;
    }
    enet_host_compress_with_range_coder(E.host);
    return 1;
}

static void drop_server(int politely_now, uint32_t reason)
{
    if (E.server == NULL) {
        return;
    }
    if (politely_now) {
        enet_peer_disconnect_now(E.server, reason);
    } else {
        enet_peer_reset(E.server);
    }
    E.server = NULL;
}

static void ct_init(void)
{
    if (enet_initialize() != 0) {
        ngnet_error("ENet: initialisation failed");
        return;
    }
    (void) ct_host_ready();
}

/* "host", "1.2.3.4", "::1" or "[::1]" into an ENet address; 0 when it does not resolve */
static int lookup(const char* text, enet_uint16 port, ENetAddress* out)
{
    char   name[256];
    size_t len = strlen(text);
    if (len >= 2 && text[0] == '[' && text[len - 1] == ']') {
        text++;
        len -= 2;
    }
    if (len >= sizeof name) {
        return 0;
    }
    memcpy(name, text, len);
    name[len] = '\0';
    memset(out, 0, sizeof *out);
#ifdef NGNET_ENET6
    if (enet_address_set_host(out, ENET_ADDRESS_TYPE_ANY, name) != 0) {
        return 0;
    }
#else
    if (enet_address_set_host(out, name) != 0) {
        return 0;
    }
#endif
    out->port = port;
    return 1;
}

static int ct_connect(const char* host, int port, int channels, uint32_t connect_data)
{
    E.error = NGNET_ERR_NONE;
    if (!ct_host_ready()) {
        return -1;
    }
    drop_server(0, 0);
    ENetAddress where;
    if (host == NULL || port <= 0 || port > 65535 || !lookup(host, (enet_uint16) port, &where)) {
        ngnet_warn("ENet: cannot resolve %s", host != NULL ? host : "(none)");
        E.error = NGNET_ERR_RESOLVE;
        return -1;
    }
    ngnet_event("net", "action=resolve host=%s", host);
    E.server = enet_host_connect(E.host, &where, (size_t) channels, connect_data);
    return E.server != NULL ? 1 : 0;
}

static int ct_poll(struct transport_event* out, int timeout_ms)
{
    memset(out, 0, sizeof *out);
    if (E.host == NULL) {
        return 0;
    }
    ENetEvent ev;
    if (enet_host_service(E.host, &ev, timeout_ms > 0 ? (enet_uint32) timeout_ms : 0) <= 0) {
        return 0;
    }
    if (ev.type == ENET_EVENT_TYPE_CONNECT) {
        out->type = TRANSPORT_EVENT_CONNECT;
    } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
        out->type   = TRANSPORT_EVENT_RECEIVE;
        out->data   = ev.packet->data;
        out->length = ev.packet->dataLength;
        out->owned  = ev.packet; /* freed by ct_done */
    } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT
#ifdef NGNET_ENET6
               || ev.type == ENET_EVENT_TYPE_DISCONNECT_TIMEOUT
#endif
    ) {
        out->type    = TRANSPORT_EVENT_DISCONNECT;
        out->reason  = ev.data;
        ev.peer->data = NULL;
        /* the peer is ENet's again: never touched after this */
        if (ev.peer == E.server) {
            E.server = NULL;
        }
    } else {
        out->type = TRANSPORT_EVENT_NONE;
    }
    return 1;
}

static void ct_done(struct transport_event* ev)
{
    ENetPacket* packet = ev->owned;
    ev->owned          = NULL;
    if (packet != NULL) {
        enet_packet_destroy(packet);
    }
}

static void ct_send_packet(int channel, const void* data, size_t length, int reliable)
{
    if (E.server == NULL) {
        return;
    }
    ENetPacket* packet = enet_packet_create(data, length, reliable ? (enet_uint32) ENET_PACKET_FLAG_RELIABLE : 0u);
    if (packet == NULL) {
        return;
    }
    /* ENet owns the packet only when the send succeeds */
    if (enet_peer_send(E.server, (enet_uint8) channel, packet) < 0) {
        enet_packet_destroy(packet);
    }
}

static int ct_channel_count(void)
{
    return E.server != NULL ? (int) E.server->channelCount : 0;
}

static unsigned int ct_round_trip(void)
{
    return E.server != NULL ? (unsigned int) E.server->roundTripTime : 0u;
}

static int ct_is_active(void)
{
    return E.server != NULL;
}

/* polite: the server answers, then the DISCONNECT event comes */
static void ct_leave(uint32_t reason)
{
    if (E.server != NULL) {
        enet_peer_disconnect(E.server, reason);
    }
}

static void ct_leave_now(uint32_t reason)
{
    drop_server(1, reason);
}

static void ct_forget(void)
{
    drop_server(0, 0);
}

static ngnet_error_code_t ct_error(void)
{
    return E.error;
}

static const char* ct_error_words(void)
{
    return "";
}

/* private ranges: 10/8, 127/8, 172.16/12, 192.168/16, 169.254/16, ::1 */
static int private_address(const char* ip)
{
    unsigned int a, b;
    if (sscanf(ip, "%u.%u.", &a, &b) == 2) {
        return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
               (a == 169 && b == 254);
    }
    return strcmp(ip, "::1") == 0;
}

int transport_enet_peer(char* out, size_t size, int* local)
{
    if (E.server == NULL || out == NULL || size == 0) {
        return 0;
    }
    if (enet_address_get_host_ip(&E.server->address, out, size) != 0) {
        out[0] = '\0';
    }
    if (local != NULL) {
        *local = private_address(out);
    }
    return 1;
}

const struct transport_impl transport_enet_impl = {
    .init             = ct_init,
    .connect          = ct_connect,
    .connect_endpoint = NULL,
    .service          = ct_poll,
    .event_done       = ct_done,
    .send             = ct_send_packet,
    .channels         = ct_channel_count,
    .rtt              = ct_round_trip,
    .active           = ct_is_active,
    .disconnect       = ct_leave,
    .disconnect_now   = ct_leave_now,
    .reset            = ct_forget,
    .error_code       = ct_error,
    .error_detail     = ct_error_words,
};

#endif
