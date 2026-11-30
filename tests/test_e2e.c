/* SPDX-License-Identifier: MIT */
/* End to end against a real master server (the Go one, a list only): the server
   announces (signed), is listed with its WebRTC port and DTLS fingerprint (what a
   browser's WebRTC direct join reads), leaves; an unlisted one is never announced.
   The joins themselves are test_room's (a room) and test_direct's (WebRTC
   direct): the master carries no signalling. Usage: test_e2e <master base url> */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "internal.h"
#include "ngnet/masterlist.h"
#include "ngnet/transport.h"

static void pump(int ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    do {
        ngnet_service();
        ngnet_sleep_ms(5);
    } while (ngnet_now_ns() < until);
}

static struct { char id[40]; int found; int webrtc; int webrtc_port; char fp[128]; } found;
static void on_row(const ngnet_list_row_t* r, void* u)
{
    (void) u;
    if (!strcmp(r->name, "e2e server")) {
        found.found = 1;
        snprintf(found.id, sizeof found.id, "%s", r->id);
        found.webrtc = r->webrtc;
        found.webrtc_port = r->webrtc_port;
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

    ngnet_server_events_t ev = {0};
    CHECK(ngnet_server_start(41920, &ev) == 0);
    CHECK(ngnet_webrtc_port() == 41921);
    int listed = 0;
    for (int i = 0; i < 100 && !listed; i++) {
        pump(50);
        listed = ngnet_master_listed();
    }
    CHECK(listed);

    /* the list shows it, with its WebRTC port and the fingerprint the server made: a browser joins it by WebRTC
       direct from these alone */
    CHECK(ngnet_list_fetch(master, on_row, NULL) >= 1);
    CHECK(found.found && found.webrtc);
    CHECK(found.webrtc_port == 41921);
    CHECK(strncmp(found.fp, "sha-256 ", 8) == 0);
    CHECK_STR(found.fp, ngnet_rtc_fingerprint());

    /* leave: the row goes away */
    ngnet_server_stop();
    found.found = 0;
    ngnet_list_fetch(master, on_row, NULL);
    CHECK(!found.found);

    /* unlisted: never announced, join code or not */
    ngnet_set("unlisted", "1");
    CHECK(ngnet_server_start(41920, &ev) == 0);
    pump(2000);
    CHECK(!ngnet_master_listed());
    ngnet_list_fetch(master, on_row, NULL);
    CHECK(!found.found);
    ngnet_server_stop();
    remove("/tmp/ngnet-e2e.key");
    remove("/tmp/ngnet-e2e.pem");
    DONE();
}
