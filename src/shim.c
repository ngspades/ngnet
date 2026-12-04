/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The ENet shim (include/ngnet/enet.h): the program's own ENet calls, with
   browser players added as ENetPeers the library owns. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>

#include "enet_real.h"
#include "internal.h"
#include "rtcpeer.h"

#define MAX_BROWSERS 512

typedef struct sevent
{
    int         type; /* ENetEventType */
    int         slot;
    ENetPacket* packet;
    uint8_t     channel;
    uint32_t    data;
    struct sevent* next;
} sevent_t;

static ENetHost* attached;
static ENetPeer  bpeers[MAX_BROWSERS];
static conn_t*   bconn[MAX_BROWSERS];
static uint8_t   bstate[MAX_BROWSERS]; /* 0 free, 1 connected, 2 closing (waiting for its DISCONNECT) */
static int       bcursor;
static sevent_t *qhead, **qtail = &qhead;
static int       wake_fd[2] = {-1, -1};
static ENetPeer* sniff_peers[8];
static int       need_start;
static uint16_t  attach_port;
/* packets sent to browsers only: ENet keeps a packet alive while a peer
   holds it, so a program that sends one packet to several peers and frees
   it when referenceCount is 0 must not see it freed under its feet. The
   data is copied at once; the reference is dropped at the next service. */
static ENetPacket** held;
static size_t       held_n, held_cap;

static void hold(ENetPacket* packet)
{
    if (held_n == held_cap) {
        size_t       cap = held_cap ? held_cap * 2 : 64;
        ENetPacket** h   = realloc(held, cap * sizeof *h);
        if (h == NULL) {
            return; /* not held: the program frees it, as ENet with no peer */
        }
        held     = h;
        held_cap = cap;
    }
    packet->referenceCount++;
    held[held_n++] = packet;
}

static void release_held(void)
{
    for (size_t i = 0; i < held_n; i++) {
        if (--held[i]->referenceCount == 0) {
            enet_packet_destroy(held[i]);
        }
    }
    held_n = 0;
}

/* ---- the browser peers ---- */

int ngnet_peer_is_browser(const ENetPeer* p)
{
    return p >= bpeers && p < bpeers + MAX_BROWSERS;
}

static int slot_of(const ENetPeer* p)
{
    return (int) (p - bpeers);
}

static int live_browsers(void)
{
    int n = 0;
    for (int i = 0; i < MAX_BROWSERS; i++) {
        n += bstate[i] == 1;
    }
    return n;
}

static int players_hook(void)
{
    return (attached != NULL ? (int) attached->connectedPeers : 0) + live_browsers();
}

static void fill_address(ENetPeer* p, const conn_t* c)
{
    memset(&p->address, 0, sizeof p->address);
#ifdef NGNET_ENET6
    int mapped = attached != NULL && attached->address.type != ENET_ADDRESS_TYPE_IPV4;
    if (c->family == 4 && !mapped) {
        p->address.type = ENET_ADDRESS_TYPE_IPV4;
        memcpy(p->address.host.v4, c->ip4, 4);
    } else {
        uint8_t a6[16] = {0};
        if (c->family == 4) {
            a6[10] = a6[11] = 0xFF;
            memcpy(a6 + 12, c->ip4, 4);
        } else {
            inet_pton(AF_INET6, c->address, a6);
        }
        p->address.type = ENET_ADDRESS_TYPE_IPV6;
        memcpy(p->address.host.v6, a6, 16);
    }
#else
    if (c->family == 4) {
        memcpy(&p->address.host, c->ip4, 4); /* network byte order, as ENet keeps it */
    }
#endif
    p->address.port = 0;
}

static void qpush(int type, int slot, ENetPacket* packet, uint8_t channel, uint32_t data)
{
    sevent_t* e = calloc(1, sizeof *e);
    if (e == NULL) {
        if (packet != NULL) {
            enet_packet_destroy(packet);
        }
        return;
    }
    e->type    = type;
    e->slot    = slot;
    e->packet  = packet;
    e->channel = channel;
    e->data    = data;
    *qtail     = e;
    qtail      = &e->next;
}

/* the events of one peer that nobody will read any more */
static void qdrop_slot(int slot)
{
    sevent_t **at = &qhead, *prev = NULL;
    while (*at != NULL) {
        sevent_t* e = *at;
        if (e->slot == slot) {
            *at = e->next;
            if (e->packet != NULL) {
                enet_packet_destroy(e->packet);
            }
            if (qtail == &e->next) {
                qtail = prev != NULL ? &prev->next : &qhead;
            }
            free(e);
            continue;
        }
        prev = e;
        at   = &e->next;
    }
}

/* a zeroed ENetPeer's lists are not valid empty lists: a program that reads
   one (enet_list_size(&peer->sentReliableCommands)) would follow NULL */
static void peer_lists_init(ENetPeer* p)
{
    enet_list_clear(&p->acknowledgements);
    enet_list_clear(&p->sentReliableCommands);
#if ENET_VERSION >= ENET_VERSION_CREATE(1, 3, 18)
    enet_list_clear(&p->outgoingSendReliableCommands); /* ENet 1.3.18 and enet6 */
#else
    enet_list_clear(&p->sentUnreliableCommands);
#endif
    enet_list_clear(&p->outgoingCommands);
    enet_list_clear(&p->dispatchedCommands);
}

static void slot_free(int slot)
{
    qdrop_slot(slot);
    bstate[slot] = 0;
    bconn[slot]  = NULL;
    memset(&bpeers[slot], 0, sizeof bpeers[slot]);
}

/* ---- the library's events, turned into ENet's ---- */

static int sh_offer(void* user, const char* ip, const char** reason)
{
    (void) user, (void) ip;
    if (live_browsers() >= MAX_BROWSERS - 1) {
        *reason = "server full";
        return 1;
    }
    /* the operator's limit when one is set; else the host's own capacity, as
       ENet refuses a connect only once every peer is taken. The program
       enforces its own player limit after CONNECT, for browsers as for UDP
       peers. (Not the listed max_players: on a server with bots as ENet
       peers that counts the bots against a classic 32.) */
    int limit = ngnet_set_max_players();
    if (limit < 0) {
        limit = attached != NULL ? (int) attached->peerCount : ngnet_eff_max_players();
    }
    if (players_hook() >= limit) {
        *reason = "server full";
        return 1;
    }
    return 0;
}

static void sh_connect(void* user, conn_t* conn, uint32_t data)
{
    (void) user;
    int slot = -1;
    for (int k = 0; k < MAX_BROWSERS; k++) {
        int i = (bcursor + k) % MAX_BROWSERS;
        if (bstate[i] == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0 || attached == NULL) {
        conn_disconnect(conn, 0, CONN_CLOSE_NOW);
        return;
    }
    bcursor      = (slot + 1) % MAX_BROWSERS;
    ENetPeer* p  = &bpeers[slot];
    memset(p, 0, sizeof *p);
    p->host           = attached;
    p->state          = ENET_PEER_STATE_CONNECTED;
    p->channelCount   = attached->channelLimit < 2 ? attached->channelLimit : 2;
    p->incomingPeerID = (enet_uint16) (0x8000 + slot);
    p->outgoingPeerID = p->incomingPeerID;
    fill_address(p, conn);
    p->roundTripTime = 0;
    peer_lists_init(p);
    p->lastReceiveTime = p->lastSendTime = enet_time_get();
    bstate[slot]     = 1;
    bconn[slot]      = conn;
    conn->owner      = p;
    qpush(ENET_EVENT_TYPE_CONNECT, slot, NULL, 0, data);
}

static void sh_receive(void* user, conn_t* conn, uint8_t channel, const uint8_t* data, size_t len)
{
    (void) user;
    ENetPeer* p = conn->owner;
    if (p == NULL || !ngnet_peer_is_browser(p) || bstate[slot_of(p)] != 1) {
        return;
    }
    ENetPacket* packet = enet_packet_create(data, len, channel == 0 ? ENET_PACKET_FLAG_RELIABLE : 0);
    if (packet == NULL) {
        return;
    }
    uint8_t ch = channel;
    if (p->channelCount > 0 && ch >= p->channelCount) {
        ch = (uint8_t) (p->channelCount - 1);
    }
    qpush(ENET_EVENT_TYPE_RECEIVE, slot_of(p), packet, ch, 0);
}

static void sh_closed(void* user, conn_t* conn)
{
    (void) user;
    ENetPeer* p = conn->owner;
    if (p == NULL || !ngnet_peer_is_browser(p) || bstate[slot_of(p)] == 0) {
        return;
    }
    bstate[slot_of(p)] = 2;
    qpush(ENET_EVENT_TYPE_DISCONNECT, slot_of(p), NULL, 0, 0);
}

static int sh_in_use(void* user, const conn_t* conn)
{
    (void) user;
    const ENetPeer* p = conn->owner;
    return p != NULL && ngnet_peer_is_browser(p) && bstate[slot_of(p)] != 0 && bconn[slot_of(p)] == conn;
}

static const ngnet_server_events_t shim_events = {NULL, sh_offer, sh_connect, sh_receive, sh_closed, sh_in_use};

/* ---- the UDP intercept: the master's HELLOINFO probe ---- */

int ngnet_intercept(ENetHost* host, ENetEvent* event)
{
    (void) event;
    static uint64_t window;
    static int      count;
    if (host->receivedDataLength >= 9 && !memcmp(host->receivedData, "HELLOINFO", 9)) {
        uint64_t now = ngnet_now_ns();
        if (now - window > 1000000000ULL) {
            window = now;
            count  = 0;
        }
        if (++count > 20) {
            return 1; /* a flood: swallowed */
        }
        char* json = ngnet_build_info();
        if (json != NULL) {
            ENetBuffer buf;
            buf.data       = json;
            buf.dataLength = strlen(json);
            /* a bare query only gets what it cannot amplify much */
            if (buf.dataLength <= 1200 || host->receivedDataLength >= buf.dataLength) {
                enet_socket_send(host->socket, &host->receivedAddress, &buf, 1);
            }
            free(json);
        }
        return 1;
    }
    return 0;
}

/* ---- attach ---- */

static void wake(void)
{
    if (wake_fd[1] >= 0) {
        char c = 1;
        if (write(wake_fd[1], &c, 1) < 0) {
            /* full: already awake */
        }
    }
}

int ngnet_attach(ENetHost* host)
{
    if (host == NULL || attached != NULL) {
        return attached == host ? 0 : -1;
    }
    ENetAddress addr;
    memset(&addr, 0, sizeof addr);
    if (enet_socket_get_address(host->socket, &addr) != 0) {
        return -1;
    }
    /* nothing is touched here, and nothing at all unless the program opts in:
       the decision is made on the first service call, so a program that
       configures the library after it made its host (a Lua config file read
       once the host is up) is still in time */
    attached    = host;
    attach_port = addr.port;
    need_start  = 1;
    return 0;
}

static void ensure_started(void)
{
    if (!need_start) {
        return;
    }
    need_start = 0;
    ngnet_cfg_t* cfg = ngnet_config();
    if (!cfg->webrtc_on || cfg->off) {
        /* opt-in: without webrtc = 1 the shim is plain ENet (no thread, no
           socket, no announce, no intercept) */
        ngnet_info("idle (ngnet_set(\"webrtc\", \"1\") or NGNET_WEBRTC=1 takes browser players)");
        attached = NULL;
        return;
    }
#ifndef NGNET_ENET6
    if (cfg->ipv6) {
        ngnet_warn("ngnet: ipv6 = 1 with an IPv4 ENet: IPv6 browsers get peer->address 0.0.0.0");
    }
#endif
    if (attached->intercept == NULL) {
        attached->intercept = ngnet_intercept;
    }
    ngnet_players_hook(players_hook);
    if (pipe(wake_fd) == 0) {
        for (int i = 0; i < 2; i++) {
            fcntl(wake_fd[i], F_SETFL, fcntl(wake_fd[i], F_GETFL) | O_NONBLOCK);
        }
        rtcw_set_wake(wake);
    }
    /* a classic announce, if the program makes one, is seen within seconds: the first announce waits for it */
    if (!ngnet_config()->name[0]) {
        ngnet_master_hold(3000);
    }
    ngnet_server_start(attach_port, &shim_events);
}

void ngnet_detach(ENetHost* host)
{
    if (host == NULL || host != attached) {
        return;
    }
    need_start = 0;
    release_held();
    if (host->intercept == ngnet_intercept) {
        host->intercept = NULL;
    }
    ngnet_server_stop();
    rtcw_set_wake(NULL);
    for (int i = 0; i < 2; i++) {
        if (wake_fd[i] >= 0) {
            close(wake_fd[i]);
            wake_fd[i] = -1;
        }
    }
    for (int i = 0; i < MAX_BROWSERS; i++) {
        if (bstate[i] != 0) {
            slot_free(i);
        }
    }
    while (qhead != NULL) {
        sevent_t* e = qhead;
        qhead       = e->next;
        if (e->packet != NULL) {
            enet_packet_destroy(e->packet);
        }
        free(e);
    }
    qtail    = &qhead;
    attached = NULL;
    ngnet_players_hook(NULL);
}

#ifdef NGNET_ENET6
ENetHost* ngnet_host_create(ENetAddressType type, const ENetAddress* address, size_t peerCount, size_t channelLimit,
                            enet_uint32 in, enet_uint32 out)
{
    ENetHost* h = enet_host_create(type, address, peerCount, channelLimit, in, out);
#else
ENetHost* ngnet_host_create(const ENetAddress* address, size_t peerCount, size_t channelLimit, enet_uint32 in,
                            enet_uint32 out)
{
    ENetHost* h = enet_host_create(address, peerCount, channelLimit, in, out);
#endif
    if (h != NULL && address != NULL && attached == NULL) {
        ngnet_attach(h);
    }
    return h;
}

void ngnet_host_destroy(ENetHost* host)
{
    if (host == attached) {
        ngnet_detach(host);
    }
    for (size_t i = 0; i < sizeof sniff_peers / sizeof *sniff_peers; i++) {
        if (sniff_peers[i] != NULL && sniff_peers[i]->host == host) {
            sniff_peers[i] = NULL;
        }
    }
    enet_host_destroy(host);
}

/* ---- the classic 0.75 announce sniffer ---- */

static int is_sniffed(const ENetPeer* p)
{
    for (size_t i = 0; i < sizeof sniff_peers / sizeof *sniff_peers; i++) {
        if (sniff_peers[i] == p) {
            return 1;
        }
    }
    return 0;
}

static void sniff_forget(const ENetPeer* p)
{
    for (size_t i = 0; i < sizeof sniff_peers / sizeof *sniff_peers; i++) {
        if (sniff_peers[i] == p) {
            sniff_peers[i] = NULL;
        }
    }
}

static void sniff(const ENetPacket* packet)
{
    ngnet_cfg_t* c = ngnet_config();
    int max, port;
    char name[96], mode[32], map[48];
    if (packet->dataLength == 1) {
        c->sniffed.players = packet->data[0];
        return;
    }
    if (ngnet_classic_announce_parse(packet->data, packet->dataLength, &max, &port, name, sizeof name, mode,
                                     sizeof mode, map, sizeof map))
    {
        c->sniffed.seen        = 1;
        c->sniffed.max_players = max;
        snprintf(c->sniffed.name, sizeof c->sniffed.name, "%s", name);
        snprintf(c->sniffed.mode, sizeof c->sniffed.mode, "%s", mode);
        snprintf(c->sniffed.map, sizeof c->sniffed.map, "%s", map);
        ngnet_master_hold(0);
    }
}

ENetPeer* ngnet_host_connect(ENetHost* host, const ENetAddress* address, size_t channelCount, enet_uint32 data)
{
    ENetPeer* p = enet_host_connect(host, address, channelCount, data);
    if (p != NULL && host != attached) {
        sniff_forget(p);
        if (data == 31) {
            for (size_t i = 0; i < sizeof sniff_peers / sizeof *sniff_peers; i++) {
                if (sniff_peers[i] == NULL) {
                    sniff_peers[i] = p;
                    break;
                }
            }
        }
    }
    return p;
}

/* ---- sending ---- */

static int browser_send(ENetPeer* peer, ENetPacket* packet)
{
    int slot = slot_of(peer);
    if (bstate[slot] != 1 || bconn[slot] == NULL) {
        return -1;
    }
    int reliable = (packet->flags & ENET_PACKET_FLAG_RELIABLE) != 0;
    peer->lastSendTime = enet_time_get();
    return conn_send(bconn[slot], reliable ? 0 : 1, packet->data, packet->dataLength, reliable) == 0 ? 0 : -1;
}

int ngnet_peer_send(ENetPeer* peer, enet_uint8 channelID, ENetPacket* packet)
{
    if (ngnet_peer_is_browser(peer)) {
        if (browser_send(peer, packet) != 0) {
            return -1;
        }
        /* as ENet: the peer holds a reference until the next service */
        hold(packet);
        return 0;
    }
    if (is_sniffed(peer)) {
        sniff(packet);
    }
    return enet_peer_send(peer, channelID, packet);
}

void ngnet_host_broadcast(ENetHost* host, enet_uint8 channelID, ENetPacket* packet)
{
    if (host == attached) {
        for (int i = 0; i < MAX_BROWSERS; i++) {
            if (bstate[i] == 1) {
                browser_send(&bpeers[i], packet);
            }
        }
    } else {
        for (size_t i = 0; i < sizeof sniff_peers / sizeof *sniff_peers; i++) {
            if (sniff_peers[i] != NULL && sniff_peers[i]->host == host) {
                sniff(packet);
                break;
            }
        }
    }
    enet_host_broadcast(host, channelID, packet);
}

void ngnet_host_flush(ENetHost* host)
{
    if (host == attached) {
        release_held();
    }
    enet_host_flush(host);
}

static void browser_close(ENetPeer* peer, enet_uint32 data, conn_close_t how)
{
    int slot = slot_of(peer);
    if (bstate[slot] != 1 || bconn[slot] == NULL) {
        return;
    }
    conn_disconnect(bconn[slot], data, how);
    if (how == CONN_CLOSE_NOW) {
        /* ENet's disconnect_now brings no event back */
        slot_free(slot);
    } else {
        /* the peer stays CONNECTED until the library's closed event comes back as its DISCONNECT */
    }
}

void ngnet_peer_disconnect(ENetPeer* peer, enet_uint32 data)
{
    if (ngnet_peer_is_browser(peer)) {
        browser_close(peer, data, CONN_CLOSE);
        return;
    }
    enet_peer_disconnect(peer, data);
}

void ngnet_peer_disconnect_later(ENetPeer* peer, enet_uint32 data)
{
    if (ngnet_peer_is_browser(peer)) {
        browser_close(peer, data, CONN_CLOSE_LATER);
        return;
    }
    enet_peer_disconnect_later(peer, data);
}

void ngnet_peer_disconnect_now(ENetPeer* peer, enet_uint32 data)
{
    if (ngnet_peer_is_browser(peer)) {
        browser_close(peer, data, CONN_CLOSE_NOW);
        return;
    }
    enet_peer_disconnect_now(peer, data);
}

void ngnet_peer_reset(ENetPeer* peer)
{
    if (ngnet_peer_is_browser(peer)) {
        browser_close(peer, 0, CONN_CLOSE_NOW);
        return;
    }
    sniff_forget(peer);
    enet_peer_reset(peer);
}

void ngnet_peer_timeout(ENetPeer* peer, enet_uint32 a, enet_uint32 b, enet_uint32 c)
{
    if (!ngnet_peer_is_browser(peer)) {
        enet_peer_timeout(peer, a, b, c);
    }
}

void ngnet_peer_ping(ENetPeer* peer)
{
    if (!ngnet_peer_is_browser(peer)) {
        enet_peer_ping(peer);
    }
}

/* ENet would queue a command on the browser's peer: the WebRTC link has
   its own congestion control and keepalive */
void ngnet_peer_throttle_configure(ENetPeer* peer, enet_uint32 interval, enet_uint32 acceleration,
                                   enet_uint32 deceleration)
{
    if (!ngnet_peer_is_browser(peer)) {
        enet_peer_throttle_configure(peer, interval, acceleration, deceleration);
    }
}

void ngnet_peer_ping_interval(ENetPeer* peer, enet_uint32 interval)
{
    if (!ngnet_peer_is_browser(peer)) {
        enet_peer_ping_interval(peer, interval);
    }
}

/* ---- events ---- */

static void refresh_rtt(void)
{
    static uint64_t last;
    uint64_t        now = ngnet_now_ns();
    if (now - last < 500000000ULL) {
        return;
    }
    last = now;
    for (int i = 0; i < MAX_BROWSERS; i++) {
        if (bstate[i] == 1 && bconn[i] != NULL) {
            bpeers[i].roundTripTime = conn_rtt(bconn[i]);
        }
    }
}

/* the next of the library's events as ENet's; 1 when *event was filled */
static int pop_event(ENetEvent* event)
{
    while (qhead != NULL) {
        sevent_t* e = qhead;
        qhead       = e->next;
        if (qhead == NULL) {
            qtail = &qhead;
        }
        memset(event, 0, sizeof *event);
        event->type      = (ENetEventType) e->type;
        event->peer      = &bpeers[e->slot];
        event->channelID = e->channel;
        event->packet    = e->packet;
        event->data      = e->data;
        if (e->type == ENET_EVENT_TYPE_RECEIVE) {
            event->peer->lastReceiveTime = enet_time_get(); /* a program's stall check reads it */
        }
        if (e->type == ENET_EVENT_TYPE_DISCONNECT) {
            event->peer->state = ENET_PEER_STATE_DISCONNECTED;
            /* the peer stays readable until the program's next service call */
            bstate[e->slot] = 2;
        }
        free(e);
        return 1;
    }
    return 0;
}

/* a browser that left: its slot is free once its DISCONNECT was delivered
   and the library let go of the conn */
static void reap(void)
{
    for (int i = 0; i < MAX_BROWSERS; i++) {
        if (bstate[i] == 2 && bpeers[i].state == ENET_PEER_STATE_DISCONNECTED) {
            int queued = 0;
            for (sevent_t* e = qhead; e != NULL; e = e->next) {
                queued |= e->slot == i;
            }
            if (!queued) {
                bstate[i]   = 0; /* the library frees the conn once in_use says no */
                memset(&bpeers[i], 0, sizeof bpeers[i]);
            }
        }
    }
}

int ngnet_host_check_events(ENetHost* host, ENetEvent* event)
{
    if (host == attached) {
        ensure_started();
    }
    if (host == attached) {
        release_held();
        reap();
        if (pop_event(event)) {
            return 1;
        }
    }
    return enet_host_check_events(host, event);
}

int ngnet_host_service(ENetHost* host, ENetEvent* event, enet_uint32 timeout)
{
    if (host != attached) {
        return enet_host_service(host, event, timeout);
    }
    uint64_t until = ngnet_now_ns() + (uint64_t) timeout * 1000000ULL;
    ensure_started();
    if (host != attached) { /* not opted in */
        return enet_host_service(host, event, timeout);
    }
    release_held();
    for (;;) {
        ngnet_service();
        refresh_rtt();
        reap();
        if (pop_event(event)) {
            return 1;
        }
        int r = enet_host_service(host, event, 0);
        if (r != 0) {
            return r;
        }
        /* a browser's event may have arrived while ENet worked */
        if (pop_event(event)) {
            return 1;
        }
        uint64_t now = ngnet_now_ns();
        if (now >= until) {
            return 0;
        }
        uint64_t ms = (until - now) / 1000000ULL;
        if (ms == 0) {
            ms = 1;
        }
        if (ms > 10) {
            ms = 10; /* the announce, the answers and ENet's own timers run from here */
        }
        struct pollfd fds[2];
        int           n = 0;
        fds[n].fd       = host->socket;
        fds[n].events   = POLLIN;
        n++;
        if (wake_fd[0] >= 0) {
            fds[n].fd     = wake_fd[0];
            fds[n].events = POLLIN;
            n++;
        }
        if (poll(fds, (nfds_t) n, (int) ms) > 0 && n == 2 && (fds[1].revents & POLLIN)) {
            char buf[64];
            while (read(wake_fd[0], buf, sizeof buf) > 0) {
            }
        }
    }
}
