/* SPDX-License-Identifier: MIT */
/* The client's ENet transport (src/transport_enet.c) against a plain ENet
   server on 127.0.0.1: connect data, CONNECT, packets on both channels both
   ways, the peer's address, a polite disconnect, a bad address. */
#include <stdint.h>
#include <string.h>

#include "check.h"
#include "enet_real.h"
#include "ngnet/transport.h"

static ENetHost* server;
static ENetPeer* client_seen;
static uint32_t  data_seen;
static int       server_disconnects;

/* the server's side of one step: echoes every packet on its channel, with the same flags */
static void server_step(void)
{
    ENetEvent e;
    while (enet_host_service(server, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) {
            client_seen = e.peer;
            data_seen   = e.data;
        } else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
            ENetPacket* back = enet_packet_create(e.packet->data, e.packet->dataLength, e.packet->flags);
            enet_peer_send(e.peer, e.channelID, back);
            enet_packet_destroy(e.packet);
        } else if (e.type == ENET_EVENT_TYPE_DISCONNECT) {
            server_disconnects++;
        }
    }
}

/* steps both sides without expecting anything from the client (its acknowledgements go out) */
static void pump(void)
{
    struct transport_event ev;
    server_step();
    while (transport_service(&ev, 5) > 0) {
        transport_event_done(&ev);
    }
    server_step();
}

/* steps both sides until the client has an event of `type` (or ~3 s pass); fills *out */
static int wait_for(int type, struct transport_event* out)
{
    for (int i = 0; i < 300; i++) {
        server_step();
        struct transport_event ev;
        while (transport_service(&ev, 10) > 0) {
            if (ev.type == type) {
                *out = ev;
                return 1;
            }
            transport_event_done(&ev);
        }
    }
    return 0;
}

int main(void)
{
    transport_init();
    transport_use_address();
    CHECK(strcmp(transport_name(), "enet") == 0);

    ENetAddress at;
    memset(&at, 0, sizeof at);
    enet_address_set_host(&at, "127.0.0.1");
    at.port = 0;
    server = enet_host_create(&at, 4, NGNET_CHANNELS, 0, 0);
    CHECK(server != NULL);
    if (server == NULL) {
        DONE();
    }
    enet_host_compress_with_range_coder(server);
    uint16_t port = server->address.port;

    /* a name that does not resolve is refused at once, with its code */
    CHECK(transport_connect("no-such-host.invalid", port, 2, 0) == -1);
    CHECK(transport_error_code() == NGNET_ERR_RESOLVE);

    CHECK(transport_connect("127.0.0.1", port, 2, 0x08101919u) == 1);
    CHECK(transport_active());
    struct transport_event ev;
    CHECK(wait_for(TRANSPORT_EVENT_CONNECT, &ev));
    for (int i = 0; i < 100 && client_seen == NULL; i++) {
        pump();
    }
    CHECK(client_seen != NULL);
    CHECK(data_seen == 0x08101919u);
    CHECK(transport_channels() == 2);

    char ip[64];
    int  local = 0;
    CHECK(transport_enet_peer(ip, sizeof ip, &local) == 1);
    CHECK(strcmp(ip, "127.0.0.1") == 0);
    CHECK(local == 1);

    /* reliable on 0, unreliable on 1: both come back with their bytes */
    transport_send(0, "hello", 5, 1);
    CHECK(wait_for(TRANSPORT_EVENT_RECEIVE, &ev));
    CHECK(ev.length == 5 && memcmp(ev.data, "hello", 5) == 0);
    transport_event_done(&ev);
    CHECK(ev.owned == NULL);
    transport_send(1, "\x01\x02\x03", 3, 0);
    CHECK(wait_for(TRANSPORT_EVENT_RECEIVE, &ev));
    CHECK(ev.length == 3 && memcmp(ev.data, "\x01\x02\x03", 3) == 0);
    transport_event_done(&ev);

    /* the polite way out: the server sees it, the client gets its DISCONNECT and no longer has a connection */
    transport_disconnect(7);
    CHECK(wait_for(TRANSPORT_EVENT_DISCONNECT, &ev));
    for (int i = 0; i < 100 && server_disconnects == 0; i++) {
        pump();
    }
    CHECK(server_disconnects == 1);
    CHECK(!transport_active());
    CHECK(transport_channels() == 0);
    CHECK(transport_enet_peer(ip, sizeof ip, &local) == 0);

    /* the same host connects again */
    CHECK(transport_connect("127.0.0.1", port, 2, 3) == 1);
    CHECK(wait_for(TRANSPORT_EVENT_CONNECT, &ev));
    transport_reset();
    CHECK(!transport_active());

    enet_host_destroy(server);
    DONE();
}
