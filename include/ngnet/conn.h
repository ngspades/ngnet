/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_CONN_H
#define NGNET_CONN_H

/*
 * ngnet: a server's view of one client connection, whatever carries it
 * (ENet, WebRTC DataChannels). The program only ever sends through conn_send
 * and hangs up through conn_disconnect, so a carrier is one more set of
 * these functions. Nothing game specific in here: the program stores whatever
 * it wants in `owner` (a player slot, a pointer, NULL while nobody owns the
 * connection).
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    CONN_CLOSE_NOW,   /* at once, no goodbye and no closed event (enet_peer_disconnect_now) */
    CONN_CLOSE_LATER, /* once the queued packets went out (a kick's text first) */
    CONN_CLOSE,       /* a polite goodbye; the closed event comes back later */
} conn_close_t;

typedef struct conn conn_t;

typedef struct conn_transport
{
    const char* name; /* "enet", "webrtc": logs and counters */
    /* 0 when the packet went into the transport's queue */
    int (*send)(conn_t* conn, uint8_t channel, const uint8_t* data, size_t len, int reliable);
    void (*disconnect)(conn_t* conn, uint32_t reason, conn_close_t how);
    uint32_t (*rtt)(const conn_t* conn); /* round trip in ms, 0 unknown */
    /* bytes queued or in flight, not yet acknowledged: a sender that must not
       run ahead of a slow link paces itself by it */
    size_t (*pending)(const conn_t* conn);
} conn_transport_t;

struct conn
{
    const conn_transport_t* transport;
    void*                   handle; /* the transport's own: a WebRTC peer, an ENetPeer* */
    void*                   owner;  /* the program's: NULL until it owns the connection */
    uint8_t                 family; /* 4 or 6 */
    uint8_t                 ip4[4]; /* IPv4 as bytes; 0.0.0.0 for IPv6 */
    char                    address[64]; /* "1.2.3.4" or "2001:db8::1" */
    /* the address as one number for a connection guard: IPv4 as it is, an
       IPv6 /64 hashed (one home has a whole /64) */
    uint32_t key;
};

static inline int conn_send(conn_t* conn, uint8_t channel, const uint8_t* data, size_t len, int reliable)
{
    return conn->transport->send(conn, channel, data, len, reliable);
}

static inline void conn_disconnect(conn_t* conn, uint32_t reason, conn_close_t how)
{
    conn->transport->disconnect(conn, reason, how);
}

static inline uint32_t conn_rtt(const conn_t* conn)
{
    return conn != NULL ? conn->transport->rtt(conn) : 0;
}

/* what the connection still holds: 0 for a transport with no queue of its own */
static inline size_t conn_pending(const conn_t* conn)
{
    return conn != NULL ? conn->transport->pending(conn) : 0;
}

/* key of an address (conn_t.key): IPv4's 32 bits, a hash of an IPv6 /64 */
uint32_t conn_key_of(const char* address);
/* an IPv6 address to the /64 it is in, "2001:db8:1:2::/64"; 0 for anything
   else (IPv4, a mapped IPv4, not an address) */
int conn_ipv6_prefix(const char* address, char* out, size_t size);

#ifdef __cplusplus
}
#endif

#endif
