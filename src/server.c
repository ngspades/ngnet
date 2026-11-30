/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The server side's entry points: start, service (the tick), stop. */
#include <string.h>

#include "internal.h"

#if !defined(NGNET_NO_WEBRTC) || !defined(NGNET_NO_MASTER)
#include <openssl/crypto.h>
#define NGNET_OPENSSL 1
#endif

static int running;

int ngnet_server_running(void)
{
    return running;
}

int ngnet_server_start(uint16_t game_port, const ngnet_server_events_t* events)
{
    ngnet_server_events_t none;
    memset(&none, 0, sizeof none);
    if (running) {
        return 0;
    }
    ngnet_cfg_t* c = ngnet_config();
    if (c->off) {
        ngnet_info("ngnet: off");
        return -1;
    }
    if (c->port > 0) {
        game_port = (uint16_t) c->port;
    }
#ifdef NGNET_OPENSSL
    /* OpenSSL's own atexit cleanup would run before a program's atexit that
       stops the library (LSD's), and the signed leave would fail: the
       library's first OpenSSL call keeps it alive until the process ends */
    OPENSSL_init_crypto(OPENSSL_INIT_NO_ATEXIT, NULL);
#endif
    int rtc = ngnet_rtc_start(game_port, events != NULL ? events : &none);
    ngnet_room_start();
    ngnet_master_start(game_port);
    running = 1;
    (void) rtc;
    return 0;
}

void ngnet_service(void)
{
    if (!running) {
        return;
    }
    ngnet_master_tick();
    ngnet_room_poll();
    ngnet_rtc_poll();
}

void ngnet_server_stop(void)
{
    if (!running) {
        return;
    }
    ngnet_master_stop();
    ngnet_room_stop();
    ngnet_rtc_stop();
    running = 0;
}

/* ---- the classic 0.75 master announce ---- */

int ngnet_classic_announce_parse(const uint8_t* d, size_t len, int* max_players, int* port, char* name,
                                 size_t name_size, char* mode, size_t mode_size, char* map, size_t map_size)
{
    if (d == NULL || len < 3 + 3 ) {
        return 0;
    }
    const char* s[3];
    size_t      at = 3;
    for (int i = 0; i < 3; i++) {
        s[i]       = (const char*) d + at;
        size_t rem = len - at;
        const char* z = memchr(s[i], '\0', rem);
        if (z == NULL) {
            return 0;
        }
        at += (size_t) (z - s[i]) + 1;
    }
    if (at > len || s[0][0] == '\0') {
        return 0;
    }
    *max_players = d[0];
    *port        = d[1] | d[2] << 8;
    ngnet_clip_utf8(name, name_size, s[0], 64);
    ngnet_clip_utf8(mode, mode_size, s[1], 16);
    ngnet_clip_utf8(map, map_size, s[2], 32);
    return 1;
}
