/* SPDX-License-Identifier: MIT */
/* The ENet shim, compiled the way a third-party server is: `-include ngnet/enet.h`, then plain ENet calls.
   A browser is simulated by the library's test hook (a fake DataChannel peer); the real libdatachannel
   path is tested by test_e2e. */
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "check.h"
#include "internal.h" /* test hooks */

#define PORT 41890

static uint64_t ms_now(void) { return ngnet_now_ns() / 1000000ULL; }

/* pumps the server and a client host until `want` events of the server arrive or time is up */
static int pump_server(ENetHost* server, ENetEvent* ev, int timeout)
{
    return enet_host_service(server, ev, (enet_uint32) timeout);
}

/* opt-in: a host made through the shim without webrtc = 1 is plain ENet */
static void test_idle(void)
{
    ngnet_set("master", "-");
    ENetAddress addr;
    addr.host = ENET_HOST_ANY;
    addr.port = PORT;
    ENetHost* server = enet_host_create(&addr, 8, 1, 0, 0);
    CHECK(server != NULL);
    ENetEvent ev;
    CHECK(enet_host_service(server, &ev, 0) == 0);
    CHECK(!ngnet_server_running());
    CHECK(server->intercept == NULL);
    enet_host_destroy(server);
}

static char last_event[512];
static void on_event(const char* name, const char* fields)
{
    snprintf(last_event, sizeof last_event, "%s %s", name, fields);
}

static void test_server(void)
{
    ngnet_set("webrtc", "1");           /* the opt-in */
    ngnet_set("master", "-");           /* no master in this test */
    ngnet_set("webrtc_port", "41891");
    ngnet_set("name", "Shim test");
    ngnet_set("max_players", "8");
    ngnet_set("key_file", "/tmp/ngnet-shim-test.key");
    ngnet_set("cert_file", "/tmp/ngnet-shim-test.pem");

    ENetAddress addr;
    addr.host = ENET_HOST_ANY;
    addr.port = PORT;
    ENetHost* server = enet_host_create(&addr, 8, 1, 0, 0);
    CHECK(server != NULL);
    /* a host with a NULL address is passed through untouched */
    ENetHost* client = enet_host_create(NULL, 1, 1, 0, 0);
    CHECK(client != NULL);

    ENetEvent ev;
    CHECK(enet_host_service(server, &ev, 0) == 0); /* starts the library */
    CHECK(ngnet_server_running());

    /* a native client connects as always */
    ENetAddress to;
    enet_address_set_host(&to, "127.0.0.1");
    to.port = PORT;
    ENetPeer* cpeer = enet_host_connect(client, &to, 1, 0);
    CHECK(cpeer != NULL);
    int native_connected = 0, client_connected = 0;
    ENetPeer* npeer = NULL;
    for (uint64_t until = ms_now() + 2000; ms_now() < until && !(native_connected && client_connected);) {
        if (pump_server(server, &ev, 5) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT) {
            native_connected = 1;
            npeer            = ev.peer;
            CHECK(!ngnet_peer_is_browser(ev.peer));
            CHECK(ev.peer >= server->peers && ev.peer < server->peers + server->peerCount);
        }
        if (enet_host_service(client, &ev, 0) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT) {
            client_connected = 1;
        }
    }
    CHECK(native_connected && client_connected);

    /* a browser connects: CONNECT with its connect data, a real peer outside host->peers */
    conn_t* bc = ngnet_rtc_test_peer("203.0.113.9", 0x08101919u);
    CHECK(bc != NULL);
    CHECK(pump_server(server, &ev, 100) > 0);
    CHECK(ev.type == ENET_EVENT_TYPE_CONNECT);
    CHECK(ev.data == 0x08101919u);
    ENetPeer* bpeer = ev.peer;
    CHECK(ngnet_peer_is_browser(bpeer));
    CHECK(!(bpeer >= server->peers && bpeer < server->peers + server->peerCount));
    CHECK(bpeer->state == ENET_PEER_STATE_CONNECTED);
    CHECK(((uint8_t*) &bpeer->address.host)[0] == 203 && ((uint8_t*) &bpeer->address.host)[3] == 9);
    bpeer->data = (void*) 0x1234; /* free for the program */
    /* what a server reads of a peer is valid: empty lists, a receive time */
    CHECK(enet_list_size(&bpeer->sentReliableCommands) == 0);
    CHECK(enet_list_size(&bpeer->outgoingCommands) == 0);
    CHECK(enet_list_size(&bpeer->acknowledgements) == 0);
    CHECK(enet_list_size(&bpeer->dispatchedCommands) == 0);
    CHECK(bpeer->lastReceiveTime != 0);
    /* ENet's per-peer tuning is a no-op on a browser (it would queue a command on it) */
    enet_peer_throttle_configure(bpeer, 1000, 2, 2);
    enet_peer_ping_interval(bpeer, 500);
    CHECK(enet_list_size(&bpeer->outgoingCommands) == 0);
    bpeer->lastReceiveTime = 1;

    /* its packets come out as real ENetPackets */
    uint8_t hello[5] = {1, 2, 3, 4, 5};
    ngnet_rtc_test_message(bc, 0, hello, sizeof hello);
    CHECK(pump_server(server, &ev, 100) > 0);
    CHECK(ev.type == ENET_EVENT_TYPE_RECEIVE && ev.peer == bpeer);
    CHECK(ev.packet->dataLength == 5 && !memcmp(ev.packet->data, hello, 5));
    CHECK(ev.packet->flags & ENET_PACKET_FLAG_RELIABLE);
    CHECK(ev.channelID == 0);
    CHECK(bpeer->lastReceiveTime != 1); /* kept up to date */
    enet_packet_destroy(ev.packet);
    ngnet_rtc_test_message(bc, 1, hello, 3); /* unreliable channel: 1 ENet channel only, so channelID 0 */
    CHECK(pump_server(server, &ev, 100) > 0 && ev.type == ENET_EVENT_TYPE_RECEIVE);
    CHECK(!(ev.packet->flags & ENET_PACKET_FLAG_RELIABLE) && ev.channelID == 0);
    enet_packet_destroy(ev.packet);

    /* enet_peer_send to a browser goes over the DataChannel; the packet is freed (no leak: referenceCount 0) */
    ENetPacket* p = enet_packet_create("pong", 4, ENET_PACKET_FLAG_RELIABLE);
    CHECK(enet_peer_send(bpeer, 0, p) == 0);
    uint8_t out[16];
    int     channel, text;
    CHECK(ngnet_rtc_test_sent(bc, out, sizeof out, &channel, &text) == 4);
    CHECK(!memcmp(out, "pong", 4) && channel == 0 && !text);

    /* broadcast reaches both kinds */
    p = enet_packet_create("all", 3, ENET_PACKET_FLAG_RELIABLE);
    enet_host_broadcast(server, 0, p);
    CHECK(ngnet_rtc_test_sent(bc, out, sizeof out, &channel, &text) == 3 && !memcmp(out, "all", 3));
    int got = 0;
    for (uint64_t until = ms_now() + 1000; ms_now() < until && !got;) {
        pump_server(server, &ev, 5);
        if (enet_host_service(client, &ev, 0) > 0 && ev.type == ENET_EVENT_TYPE_RECEIVE) {
            CHECK(ev.packet->dataLength == 3 && !memcmp(ev.packet->data, "all", 3));
            enet_packet_destroy(ev.packet);
            got = 1;
        }
    }
    CHECK(got);

    /* one packet to several peers, freed by the program when referenceCount is 0 (LSD's send loop):
       the browser holds a reference until the next service, as an ENet peer does */
    conn_t*   bcm = ngnet_rtc_test_peer("203.0.113.10", 0);
    CHECK(pump_server(server, &ev, 100) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT);
    ENetPeer* bm  = ev.peer;
    p = enet_packet_create("multi", 5, ENET_PACKET_FLAG_RELIABLE);
    CHECK(enet_peer_send(bpeer, 0, p) == 0);
    CHECK(enet_peer_send(bm, 0, p) == 0);
    CHECK(p->referenceCount > 0); /* the program must not free it now */
    CHECK(ngnet_rtc_test_sent(bc, out, sizeof out, &channel, &text) == 5);
    CHECK(ngnet_rtc_test_sent(bcm, out, sizeof out, &channel, &text) == 5 && !memcmp(out, "multi", 5));
    pump_server(server, &ev, 0); /* released here (ASan: no leak, no double free) */
    enet_peer_disconnect_now(bm, 0);

    /* IPv4 only by default: an IPv6 browser's offer is refused */
    ngnet_set_event(on_event);
    ngnet_rtc_offer("o-v6", "v=0", "2001:db8::1");
    CHECK(strstr(last_event, "IPv4 players only") != NULL);
    ngnet_set_event(NULL);

    /* the live player count counts both */
    CHECK(ngnet_eff_players() == 2);

    /* the gate: the operator's max_players when set, else the host's peerCount (8 here) */
    const char* why;
    ngnet_set("max_players", "2");
    CHECK(ngnet_rtc_test_gate("198.51.100.20", &why) != 0 && why != NULL);
    ngnet_set("max_players", "0"); /* unset: the listed max is the classic 32, the gate is the host's 8 */
    CHECK(ngnet_rtc_test_gate("198.51.100.20", &why) == 0);
    ngnet_set("max_players", "8");

    /* the key and the DTLS certificate hold private keys: 0600 */
    struct stat st;
    CHECK(ngnet_key_open()); /* made at the first announce; no master here */
    CHECK(stat("/tmp/ngnet-shim-test.key", &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(stat("/tmp/ngnet-shim-test.pem", &st) == 0 && (st.st_mode & 0777) == 0600);

    /* timeouts are honoured: nothing happens, service returns 0 after about the time asked */
    uint64_t t0 = ms_now();
    CHECK(pump_server(server, &ev, 120) == 0);
    uint64_t waited = ms_now() - t0;
    CHECK(waited >= 100 && waited < 400);

    /* a browser's own goodbye: a DISCONNECT event */
    ngnet_rtc_test_close(bc);
    CHECK(pump_server(server, &ev, 100) > 0);
    CHECK(ev.type == ENET_EVENT_TYPE_DISCONNECT && ev.peer == bpeer);
    CHECK(bpeer->data == (void*) 0x1234);

    /* the server disconnects a browser: the goodbye text goes out, then DISCONNECT comes back */
    conn_t* bc2 = ngnet_rtc_test_peer("2001:db8::7", 3);
    CHECK(pump_server(server, &ev, 100) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT);
    ENetPeer* b2 = ev.peer;
    enet_peer_disconnect(b2, 5);
    CHECK(ngnet_rtc_test_sent(bc2, out, sizeof out, &channel, &text) == strlen("disconnect 5") && text);
    CHECK(!memcmp(out, "disconnect 5", 12));
    CHECK(pump_server(server, &ev, 100) > 0 && ev.type == ENET_EVENT_TYPE_DISCONNECT && ev.peer == b2);

    /* disconnect_now brings no event */
    conn_t* bc3 = ngnet_rtc_test_peer("198.51.100.4", 3);
    CHECK(pump_server(server, &ev, 100) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT);
    enet_peer_disconnect_now(ev.peer, 9);
    CHECK(ngnet_rtc_test_sent(bc3, out, sizeof out, &channel, &text) == strlen("disconnect 9"));
    CHECK(pump_server(server, &ev, 50) == 0);

    /* the native peer still works */
    enet_peer_send(npeer, 0, enet_packet_create("n", 1, ENET_PACKET_FLAG_RELIABLE));
    enet_peer_disconnect_now(cpeer, 0);

    enet_host_destroy(client);
    enet_host_destroy(server);
    CHECK(!ngnet_server_running());
    remove("/tmp/ngnet-shim-test.key");
    remove("/tmp/ngnet-shim-test.pem");
}

/* the "server full" gate on a server with more players than a classic 32
   (bots that are ENet peers count as players): unset, the gate is the host's
   peerCount, not the listed max */
static void test_gate(void)
{
    ngnet_set("webrtc", "1");
    ngnet_set("master", "-");
    ngnet_set("webrtc_port", "41893");
    ngnet_set("max_players", "0"); /* unset: the listing shows the classic 32 */
    ENetAddress addr;
    addr.host = ENET_HOST_ANY;
    addr.port = PORT + 2;
    ENetHost* server = enet_host_create(&addr, 64, 1, 0, 0);
    CHECK(server != NULL);
    ENetEvent ev;
    while (enet_host_service(server, &ev, 0) > 0) {
    }
    CHECK(ngnet_server_running());
    CHECK(ngnet_eff_max_players() == 32);
    char ip[32];
    int  n = 0;
    for (; n < 40; n++) {
        snprintf(ip, sizeof ip, "198.51.100.%d", n + 1);
        CHECK(ngnet_rtc_test_peer(ip, 3) != NULL);
    }
    const char* why;
    CHECK(ngnet_rtc_test_gate("203.0.113.50", &why) == 0); /* 40 players, 64 slots */
    for (; n < 64; n++) {
        snprintf(ip, sizeof ip, "198.51.100.%d", n + 1);
        CHECK(ngnet_rtc_test_peer(ip, 3) != NULL);
    }
    CHECK(ngnet_rtc_test_gate("203.0.113.50", &why) != 0 && why != NULL); /* every slot taken */
    ngnet_set("max_players", "100"); /* set: the operator's limit wins */
    CHECK(ngnet_rtc_test_gate("203.0.113.50", &why) == 0);
    ngnet_set("max_players", "30");
    CHECK(ngnet_rtc_test_gate("203.0.113.50", &why) != 0);
    enet_host_destroy(server);
    CHECK(!ngnet_server_running());
    remove("/tmp/ngnet-shim-test.key");
    remove("/tmp/ngnet-shim-test.pem");
}

int main(void)
{
    enet_initialize();
    test_idle();
    test_server();
    test_gate();
    DONE();
}
