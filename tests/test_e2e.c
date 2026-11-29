/* SPDX-License-Identifier: GPL-3.0-or-later */
/* End to end against a real master server (the Go one): the server announces
   (signed), is listed, a client in the same process joins it over real WebRTC
   through the master's signalling (libdatachannel on both sides), packets go both
   ways on both channels, the server leaves. Usage: test_e2e <master base url> */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "internal.h"
#include "ngnet/masterlist.h"
#include "ngnet/transport.h"

static int      connects, closes, offers;
static uint32_t connect_data;
static conn_t*  last;
static uint8_t  got[64];
static size_t   got_len;
static int      got_channel = -1;

static int on_offer(void* u, const char* ip, const char** why)
{
    (void) u, (void) why;
    offers++;
    CHECK(ip != NULL && ip[0] != 0);
    return 0;
}
static void on_connect(void* u, conn_t* c, uint32_t d)
{
    (void) u;
    connects++;
    connect_data = d;
    last         = c;
}
static void on_receive(void* u, conn_t* c, uint8_t ch, const uint8_t* d, size_t n)
{
    (void) u;
    got_channel = ch;
    got_len     = n < sizeof got ? n : sizeof got;
    memcpy(got, d, got_len);
    (void) c;
}
static void on_closed(void* u, conn_t* c)
{
    (void) u, (void) c;
    closes++;
}

static void pump(int ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    do {
        ngnet_service();
        struct transport_event ev;
        if (transport_active()) {
            while (transport_service(&ev, 5) > 0) {
                if (ev.type == TRANSPORT_EVENT_RECEIVE) {
                    got_len     = ev.length < sizeof got ? ev.length : sizeof got;
                    memcpy(got, ev.data, got_len);
                    got_channel = -2; /* the client's own receive */
                }
                transport_event_done(&ev);
            }
        } else {
            ngnet_sleep_ms(5);
        }
    } while (ngnet_now_ns() < until);
}

static int wait_for(int* flag, int want, int ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    while (*flag < want && ngnet_now_ns() < until) {
        pump(20);
    }
    return *flag >= want;
}

static struct { char id[40]; int found; int webrtc; char fp[100]; } found;
static void on_row(const ngnet_list_row_t* r, void* u)
{
    (void) u;
    if (!strcmp(r->name, "e2e server")) {
        found.found = 1;
        snprintf(found.id, sizeof found.id, "%s", r->id);
        found.webrtc = r->webrtc;
        snprintf(found.fp, sizeof found.fp, "%s", r->dtls_fingerprint);
        CHECK_STR(r->map, "e2emap");
        CHECK_STR(r->game_mode, "ctf");
        if (getenv("NGNET_PROTOCOL")) { /* a master that takes any protocol label (NGNET_PROTOCOL=custom-1.2) */
            CHECK_STR(r->game_version, getenv("NGNET_PROTOCOL"));
        }
        CHECK(r->players_max == 12);
        CHECK(r->info_json != NULL);
    }
}

static void print_event(const char* n, const char* f)
{
    if (getenv("NGNET_TEST_VERBOSE")) {
        fprintf(stderr, "EVT %s %s\n", n, f);
    }
}

int main(int argc, char** argv)
{
    ngnet_set_event(print_event);
    if (argc < 2) {
        fprintf(stderr, "usage: test_e2e <master url>\n");
        return 2;
    }
    const char* master = argv[1];
    ngnet_set("master", master);
    ngnet_set("name", "e2e server");
    ngnet_set("map", "e2emap");
    ngnet_set("mode", "ctf");
    ngnet_set("max_players", "12");
    ngnet_set("webrtc_port", "41921");
    ngnet_set("bind", "127.0.0.1"); /* a machine may not reach its own LAN address: loopback only */
    ngnet_set("stun", "");
    ngnet_set("key_file", "/tmp/ngnet-e2e.key");
    ngnet_set("cert_file", "/tmp/ngnet-e2e.pem");
    remove("/tmp/ngnet-e2e.key");

    ngnet_server_events_t ev = {NULL, on_offer, on_connect, on_receive, on_closed, NULL};
    CHECK(ngnet_server_start(41920, &ev) == 0);
    CHECK(ngnet_webrtc_port() == 41921);
    int listed = 0;
    for (int i = 0; i < 100 && !listed; i++) {
        pump(50);
        listed = ngnet_master_listed();
    }
    CHECK(listed);

    /* the list shows it, with the fingerprint the server made and a WebRTC flag */
    CHECK(ngnet_list_fetch(master, on_row, NULL) >= 1);
    CHECK(found.found && found.webrtc);
    CHECK(strncmp(found.fp, "sha-256 ", 8) == 0);

    /* a client joins by the row's id: signed announce, long poll, offer, answer, ICE, DTLS, channels, "connect 7" */
    ngnet_endpoint_t ep = {master, found.id, NULL, NULL, "", "127.0.0.1"};
    CHECK(transport_connect_endpoint(&ep, 2, 7) == 1);
    CHECK(wait_for(&connects, 1, 25000));
    CHECK(connect_data == 7);
    CHECK(offers == 1);
    CHECK(strcmp(transport_name(), "webrtc") == 0);

    /* both channels, both ways */
    transport_send(0, "ping", 4, 1);
    pump(500);
    CHECK(got_channel == 0 && got_len == 4 && !memcmp(got, "ping", 4));
    transport_send(1, "fast", 4, 0);
    pump(500);
    CHECK(got_channel == 1 && got_len == 4 && !memcmp(got, "fast", 4));
    CHECK(conn_send(last, 0, (const uint8_t*) "pong", 4, 1) == 0);
    got_channel = -1;
    pump(500);
    CHECK(got_channel == -2 && got_len == 4 && !memcmp(got, "pong", 4));
    CHECK(conn_send(last, 1, (const uint8_t*) "udp!", 4, 0) == 0);
    pump(500);
    CHECK(!memcmp(got, "udp!", 4));
    CHECK(ngnet_server_count() == 1);

    /* the client leaves */
    transport_disconnect(0);
    CHECK(wait_for(&closes, 1, 10000));

    /* a wrong id: the master says it is not listed, as a code the program can translate */
    ngnet_endpoint_t bad = {master, "0000000000000000", NULL, NULL, "", "127.0.0.1"};
    int started = 0; /* 0: the last worker is still going home; the caller retries */
    for (int i = 0; i < 100 && started != 1; i++) {
        started = transport_connect_endpoint(&bad, 2, 7);
        if (started != 1) {
            pump(20);
        }
    }
    CHECK(started == 1);
    for (int i = 0; i < 100 && transport_error_code() == NGNET_ERR_NONE; i++) {
        pump(50);
    }
    CHECK(transport_error_code() == NGNET_ERR_NOT_LISTED);
    CHECK_STR(transport_error(), "The server is not listed any more");
    transport_reset();
    pump(200);

    /* leave: the row goes away */
    ngnet_server_stop();
    found.found = 0;
    ngnet_list_fetch(master, on_row, NULL);
    CHECK(!found.found);

    /* a join code: an unlisted match a friend joins by the code, with no forwarded port and no list row */
    ngnet_set("join_code", "K7M2XR");
    ngnet_set("unlisted", "1");
    CHECK(ngnet_server_start(41920, &ev) == 0);
    for (int i = 0; i < 100 && !ngnet_master_listed(); i++) {
        pump(50);
    }
    CHECK(ngnet_master_listed());
    CHECK_STR(ngnet_join_code(), "K7M2XR");
    ngnet_endpoint_t by_code = {master, NULL, "k7m-2xr", NULL, "", "127.0.0.1"};
    started = 0;
    for (int i = 0; i < 100 && started != 1; i++) {
        started = transport_connect_endpoint(&by_code, 2, 9);
        if (started != 1) {
            pump(20);
        }
    }
    CHECK(started == 1);
    CHECK(wait_for(&connects, 2, 25000));
    CHECK(connect_data == 9);
    transport_disconnect(0);
    CHECK(wait_for(&closes, 2, 10000));
    ngnet_endpoint_t no_code = {master, NULL, "ZZZ-ZZZ", NULL, "", "127.0.0.1"};
    for (int i = 0; i < 100 && transport_connect_endpoint(&no_code, 2, 9) != 1; i++) {
        pump(20);
    }
    for (int i = 0; i < 100 && transport_error_code() == NGNET_ERR_NONE; i++) {
        pump(50);
    }
    CHECK(transport_error_code() == NGNET_ERR_CODE_NOT_FOUND);
    transport_reset();
    pump(200);
    ngnet_server_stop();
    remove("/tmp/ngnet-e2e.key");
    remove("/tmp/ngnet-e2e.pem");
    DONE();
}
