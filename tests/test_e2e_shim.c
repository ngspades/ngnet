/* SPDX-License-Identifier: MIT */
/* The zero-config path against a real master server: a program that only
   speaks ENet (compiled with `-include ngnet/enet.h`, no ngnet call except ngnet_set for the master's address) creates
   its host, announces to the classic master as a 0.75 server does, and is then listed with a signed row carrying the
   classic announce's name, and a friend (a real WebRTC client in this process) joins the match's room by its code
   (Atyha over an in-memory hub in place of the relays) and plays on it through ENet events.
   Usage: test_e2e_shim <master base url> */
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "internal.h"
#include "ngnet/masterlist.h"
#include "ngnet/transport.h"

#define PORT 41930

static int  found, signed_row;
static char idbuf[40];
static char version[32];
static void on_row(const ngnet_list_row_t* r, void* u)
{
    (void) u;
    if (!strcmp(r->name, "Zero Config")) {
        found      = 1;
        signed_row = r->key[0] != 0 && r->webrtc; /* a classic row has an id too, but no key */
        snprintf(idbuf, sizeof idbuf, "%s", r->id);
        snprintf(version, sizeof version, "%s", r->game_version);
        CHECK_STR(r->map, "pyramid");
        CHECK_STR(r->game_mode, "tdm");
        CHECK(r->players_max == 20);
    }
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        return 2;
    }
    const char* master    = argv[1];
    const char* enet_port = getenv("NGNET_MASTER_ENET_PORT") ? getenv("NGNET_MASTER_ENET_PORT") : "48886";
    /* the program's own code: ENet only */
    enet_initialize();
    ngnet_set("webrtc", "1"); /* the opt-in */
    ngnet_set("master", master); /* "ngnet_set(...) lines in config.lua" */
    ngnet_set("bind", "127.0.0.1");
    ngnet_set("stun", "");
    ngnet_set("webrtc_port", "41931");
    ngnet_set("key_file", "/tmp/ngnet-e2es.key");
    ngnet_set("cert_file", "/tmp/ngnet-e2es.pem");
    ngnet_set("join_code", "HK4M-7TRW");
    atyha_memory_hub* hub = atyha_memory_hub_create();
    ngnet_atyha_test_hub(hub);
    remove("/tmp/ngnet-e2es.key");
    ENetAddress addr = {ENET_HOST_ANY, PORT};
    ENetHost*   host = enet_host_create(&addr, 20, 1, 0, 0);
    ENetHost*   ml   = enet_host_create(NULL, 4, 1, 0, 0); /* the masterlist client's own host */
    CHECK(host && ml);

    ENetAddress maddr;
    enet_address_set_host(&maddr, "127.0.0.1");
    maddr.port = (enet_uint16) atoi(enet_port);
    ENetPeer* mp = enet_host_connect(ml, &maddr, 1, 31);
    CHECK(mp != NULL);
    ENetEvent ev;
    int       mconnected = 0, browser = 0, got_packet = 0, left = 0, sent_announce = 0;
    ENetPeer* bpeer = NULL;
    struct transport_event te;
    int started = 0, listed = 0;
    ngnet_endpoint_t ep = {.join_code = "hk4m 7trw", .stun = "", .bind_address = "127.0.0.1"};

    for (uint64_t until = ngnet_now_ns() + 60000000000ULL; ngnet_now_ns() < until && !left;) {
        while (enet_host_service(ml, &ev, 0) > 0) {
            if (ev.type == ENET_EVENT_TYPE_CONNECT) {
                mconnected = 1;
            }
            if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                enet_packet_destroy(ev.packet);
            }
        }
        if (mconnected && !sent_announce) {
            uint8_t pkt[80] = {20, PORT & 0xFF, PORT >> 8};
            size_t  n       = 3;
            memcpy(pkt + n, "Zero Config\0tdm\0pyramid\0", 24);
            n += 24;
            enet_peer_send(mp, 0, enet_packet_create(pkt, n, ENET_PACKET_FLAG_RELIABLE));
            uint8_t players = 1;
            enet_peer_send(mp, 0, enet_packet_create(&players, 1, ENET_PACKET_FLAG_RELIABLE));
            sent_announce = 1;
        }
        /* the program's tick: its own enet_host_service on its game host */
        int r = enet_host_service(host, &ev, 10);
        if (r > 0) {
            if (ev.type == ENET_EVENT_TYPE_CONNECT) {
                browser = 1;
                bpeer   = ev.peer;
                CHECK(ngnet_peer_is_browser(bpeer));
                CHECK(ev.data == 0x1234);
                CHECK(bpeer->roundTripTime == 0 || bpeer->roundTripTime < 5000);
                bpeer->data = (void*) 77;
            } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                CHECK(ev.peer == bpeer && ev.peer->data == (void*) 77);
                CHECK(ev.packet->dataLength == 5 && !memcmp(ev.packet->data, "hello", 5));
                got_packet = 1;
                enet_peer_send(ev.peer, 0, enet_packet_create("world", 5, ENET_PACKET_FLAG_RELIABLE));
                enet_packet_destroy(ev.packet);
            } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT && ev.peer == bpeer) {
                left = 1;
            }
        }
        if (!listed && sent_announce) {
            found = 0;
            ngnet_list_fetch(master, on_row, NULL);
            if (found && signed_row) {
                listed = 1;
            }
        }
        if (listed && !started) {
            CHECK(idbuf[0] != 0);
            CHECK(ngnet_room_state() == NGNET_ROOM_OPEN);
            CHECK(transport_connect_endpoint(&ep, 2, 0x1234) == 1);
            started = 2;
        }
        if (started == 2 && transport_active()) {
            while (transport_service(&te, 0) > 0) {
                if (te.type == TRANSPORT_EVENT_CONNECT) {
                    transport_send(0, "hello", 5, 1);
                } else if (te.type == TRANSPORT_EVENT_RECEIVE) {
                    CHECK(te.length == 5 && !memcmp(te.data, "world", 5));
                    transport_event_done(&te);
                    transport_disconnect(0);
                    continue;
                }
                transport_event_done(&te);
            }
        }
    }
    CHECK(listed);
    CHECK(signed_row);
    CHECK_STR(version, "0.75"); /* protocol defaults to 0.75 when the classic announce was seen */
    if (!(browser && got_packet && left)) fprintf(stderr, "transport error %d: %s\n", transport_error_code(), transport_error());
    CHECK(browser && got_packet && left);

    enet_host_destroy(ml);
    enet_host_destroy(host); /* detaches: leave to the master, the room closed */
    ngnet_atyha_test_hub(NULL);
    atyha_memory_hub_destroy(hub);
    found = 0;
    ngnet_list_fetch(master, on_row, NULL);
    CHECK(!found || !signed_row);
    remove("/tmp/ngnet-e2es.key");
    remove("/tmp/ngnet-e2es.pem");
    DONE();
}
