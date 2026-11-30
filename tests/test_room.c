/* SPDX-License-Identifier: MIT */
/* A friend's room by its join code: a ngnet server opens it (join_code, join_password), the desktop client
   (transport_rtc.c) joins it through Atyha, real WebRTC on both sides (libdatachannel, loopback). The room's
   messages go through Atyha's in-memory hub (no network) by default; `test_room live` goes through the public
   Nostr relays instead, and is skipped (77) unless NGNET_LIVE_RELAYS=1.
   Checks: the right password connects (both channels, both ways, the friend's address found by ICE), the wrong
   one is NGNET_ERR_WRONG_PASSWORD, a refusal is NGNET_ERR_SERVER_REFUSED with the server's words, a code nobody
   hosts is NGNET_ERR_CODE_NOT_FOUND, a bad code and a desktop WebRTC direct endpoint are refused at once. */
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "internal.h"
#include "ngnet/p2p.h"
#include "ngnet/transport.h"

static int      connects, closes, offers_blank, offers_addressed, refuse;
static uint32_t connect_data;
static conn_t*  last;
static uint8_t  got[64];
static size_t   got_len;
static int      got_channel = -1;
static int      live;

static int on_offer(void* u, const char* ip, const char** why)
{
    (void) u;
    if (ip[0] == '\0') {
        offers_blank++; /* the room's friend: no address yet */
    } else {
        offers_addressed++; /* the same friend at "connect", its address found by ICE */
    }
    if (refuse) {
        *why = "server full";
        return 1;
    }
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
    (void) u, (void) c;
    got_channel = ch;
    got_len     = n < sizeof got ? n : sizeof got;
    memcpy(got, d, got_len);
}
static void on_closed(void* u, conn_t* c)
{
    (void) u, (void) c;
    closes++;
}

static int saw_open_line;
static void on_log(int level, const char* text)
{
    if (strstr(text, "Room ") && strstr(text, " open: friends join by its code ")) {
        saw_open_line = 1;
    }
    if (live || getenv("NGNET_TEST_VERBOSE")) {
        fprintf(stderr, "[%d] %s\n", level, text);
    }
}

static int pump(int ms)
{
    int      disconnected = 0;
    uint64_t until        = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    do {
        ngnet_service();
        struct transport_event ev;
        if (transport_active()) {
            while (transport_service(&ev, 5) > 0) {
                if (ev.type == TRANSPORT_EVENT_RECEIVE) {
                    got_len = ev.length < sizeof got ? ev.length : sizeof got;
                    memcpy(got, ev.data, got_len);
                    got_channel = -2; /* the client's own receive */
                } else if (ev.type == TRANSPORT_EVENT_DISCONNECT) {
                    disconnected = 1;
                }
                transport_event_done(&ev);
            }
        } else {
            ngnet_sleep_ms(5);
        }
    } while (ngnet_now_ns() < until && !disconnected);
    return disconnected;
}

static int wait_for(int* flag, int want, int ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    while (*flag < want && ngnet_now_ns() < until) {
        pump(20);
    }
    return *flag >= want;
}

/* starts a join (retrying while the last worker goes home), then waits for its failure: the code it ended with */
static ngnet_error_code_t join_fails(const ngnet_endpoint_t* ep, int ms)
{
    int started = 0;
    for (int i = 0; i < 200 && started != 1; i++) {
        started = transport_connect_endpoint(ep, 2, 9);
        if (started != 1) {
            pump(20);
        }
    }
    CHECK(started == 1);
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    while (ngnet_now_ns() < until && !pump(50)) {
    }
    ngnet_error_code_t code = transport_error_code();
    transport_reset();
    pump(100);
    return code;
}

int main(int argc, char** argv)
{
    live = argc > 1 && !strcmp(argv[1], "live");
    if (live && (getenv("NGNET_LIVE_RELAYS") == NULL || strcmp(getenv("NGNET_LIVE_RELAYS"), "1") != 0)) {
        printf("skipped: NGNET_LIVE_RELAYS=1 runs the room over the public Nostr relays\n");
        return 77;
    }
    ngnet_set_log(on_log);
    atyha_memory_hub* hub = NULL;
    if (!live) {
        hub = atyha_memory_hub_create();
        ngnet_atyha_test_hub(hub);
    }
    /* a fresh code on the real relays: nobody else's room */
    char code[16], shown[16];
    snprintf(code, sizeof code, "%s", live ? p2p_code_generate() : "HK4M7TRW");
    p2p_code_display(code, shown, sizeof shown);
    ngnet_set("master", "-"); /* no master: a room needs none */
    ngnet_set("name", "room test");
    ngnet_set("webrtc_port", "41941");
    ngnet_set("bind", "127.0.0.1"); /* a machine may not reach its own LAN address: loopback only */
    ngnet_set("stun", "");
    ngnet_set("join_code", shown); /* "XXXX - XXXX": pasted forms are fine */
    ngnet_set("join_password", "open sesame");

    ngnet_server_events_t ev = {NULL, on_offer, on_connect, on_receive, on_closed, NULL};
    CHECK(ngnet_server_start(41940, &ev) == 0);
    CHECK(ngnet_webrtc_port() == 41941);
    CHECK_STR(ngnet_join_code(), code);
    for (int i = 0; i < 300 && ngnet_room_state() != NGNET_ROOM_OPEN; i++) {
        pump(50);
    }
    CHECK(ngnet_room_state() == NGNET_ROOM_OPEN);
    CHECK(saw_open_line);
    int wait = live ? 60000 : 25000;

    /* the right password: a friend joins by the code alone, as typed */
    char typed[24];
    snprintf(typed, sizeof typed, "ngspades://%.4s-%.4s/", code, code + 4);
    for (char* c = typed + 11; *c; c++) {
        *c = (char) (*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    }
    ngnet_endpoint_t ep = {.join_code = typed, .password = "open sesame", .stun = "", .bind_address = "127.0.0.1"};
    CHECK(transport_connect_endpoint(&ep, 2, 7) == 1);
    CHECK(wait_for(&connects, 1, wait));
    CHECK(connect_data == 7);
    CHECK(offers_blank == 1 && offers_addressed == 1);
    CHECK(strcmp(transport_name(), "webrtc") == 0);
    CHECK(last != NULL && !strcmp(last->address, "127.0.0.1")); /* found by ICE */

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
    CHECK(ngnet_server_count() == 1);
    transport_disconnect(0);
    CHECK(wait_for(&closes, 1, 10000));

    /* the wrong password */
    ngnet_endpoint_t wrong = ep;
    wrong.password         = "open barley";
    CHECK(join_fails(&wrong, wait) == NGNET_ERR_WRONG_PASSWORD);
    CHECK_STR(ngnet_error_string(NGNET_ERR_WRONG_PASSWORD), "Wrong password");
    CHECK(connects == 1);

    /* the server refuses (its offer callback): its own words reach the friend */
    refuse = 1;
    int started = 0;
    for (int i = 0; i < 200 && started != 1; i++) {
        started = transport_connect_endpoint(&ep, 2, 9);
        if (started != 1) {
            pump(20);
        }
    }
    CHECK(started == 1);
    for (uint64_t until = ngnet_now_ns() + (uint64_t) wait * 1000000ULL; ngnet_now_ns() < until && !pump(50);) {
    }
    CHECK(transport_error_code() == NGNET_ERR_SERVER_REFUSED);
    CHECK_STR(transport_error(), "server full");
    transport_reset();
    pump(100);
    refuse = 0;

    /* a code nobody hosts (Atyha's deadline shortened for the test) */
    ngnet_atyha_test_timeout(3000);
    char other[16];
    do {
        snprintf(other, sizeof other, "%s", p2p_code_generate());
    } while (!strcmp(other, code));
    ngnet_endpoint_t nobody = {.join_code = other, .stun = "", .bind_address = "127.0.0.1"};
    CHECK(join_fails(&nobody, wait) == NGNET_ERR_CODE_NOT_FOUND);
    ngnet_atyha_test_timeout(0);

    /* refused at once: not a code; WebRTC direct on the desktop */
    ngnet_endpoint_t bad = {.join_code = "HK4M-7TRO"};
    CHECK(transport_connect_endpoint(&bad, 2, 9) == -1);
    CHECK(transport_error_code() == NGNET_ERR_BAD_CODE);
    ngnet_endpoint_t direct = {.address = "127.0.0.1", .webrtc_port = 41941, .fingerprint = ngnet_rtc_fingerprint()};
    CHECK(transport_connect_endpoint(&direct, 2, 9) == -1);
    CHECK(transport_error_code() == NGNET_ERR_BAD_ENDPOINT);

    ngnet_server_stop();
    CHECK(ngnet_room_state() == NGNET_ROOM_OFF);
    pump(200);
    if (hub != NULL) {
        ngnet_atyha_test_hub(NULL);
        atyha_memory_hub_destroy(hub);
    }
    DONE();
}
