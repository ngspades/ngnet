/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The match's room (join_code, and join_password when it has one): a friend
   joins by the code alone, with no port forwarded and no server of ours in
   between. Atyha (deps/atyha, github.com/ngspades/atyha) opens the room on
   public Nostr relays; a friend's offer comes from there, is answered by
   rtcsrv.c, and the answer goes back through the relays. The code (and the
   password) authenticate the friend (CPace), so the relays learn nothing
   they could join or tamper with. The host side of spec/atyha-v1.md, polled
   on the tick; the relays' WebSocket is libdatachannel's own.

   The log says "Room <CODE> open: friends join by its code <XXXX-XXXX>" once a
   relay confirmed the room (a game's client may read it from a listen
   server's log) and "Room <CODE> closed: <why>" when it could not open. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atyha.h>
#include <atyha_libdatachannel.h>

#include "internal.h"
#include "ngnet/p2p.h"

/* no relay confirmed the room by then: the host is told (it may still open later) */
#define ROOM_OPEN_WAIT_MS 30000

static struct
{
    atyha_ws_backend*    ws;
    atyha_host*          host;
    ngnet_atyha_relays_t relays;
    char                 code[16];
    int64_t              started;
    int                  open;
    int                  said_closed;
} room;

static char room_code[16]; /* ngnet_join_code: kept while the server runs */

/* ---- Atyha's transport, shared with the desktop joiner (transport_rtc.c) ---- */

static atyha_memory_hub* test_hub;
static int               test_timeout;
static pthread_mutex_t   test_mu = PTHREAD_MUTEX_INITIALIZER;

/* the in-memory hub is not thread safe: every call through one lock */
typedef struct locked_bus
{
    atyha_bus  base;
    atyha_bus* inner;
} locked_bus;

static void locked_publish(atyha_bus* b, const char* message, int64_t now)
{
    pthread_mutex_lock(&test_mu);
    ((locked_bus*) b)->inner->publish(((locked_bus*) b)->inner, message, now);
    pthread_mutex_unlock(&test_mu);
}

static int locked_poll(atyha_bus* b, int64_t now, atyha_bus_event* ev)
{
    pthread_mutex_lock(&test_mu);
    int r = ((locked_bus*) b)->inner->poll(((locked_bus*) b)->inner, now, ev);
    pthread_mutex_unlock(&test_mu);
    return r;
}

static void locked_destroy(atyha_bus* b)
{
    pthread_mutex_lock(&test_mu);
    ((locked_bus*) b)->inner->destroy(((locked_bus*) b)->inner);
    pthread_mutex_unlock(&test_mu);
    free(b);
}

static atyha_bus* locked_open(void* hub, const char* topic)
{
    locked_bus* b = calloc(1, sizeof *b);
    if (b == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&test_mu);
    b->inner = atyha_memory_bus_open(hub, topic);
    pthread_mutex_unlock(&test_mu);
    if (b->inner == NULL) {
        free(b);
        return NULL;
    }
    b->base.publish = locked_publish;
    b->base.poll    = locked_poll;
    b->base.destroy = locked_destroy;
    return &b->base;
}

void ngnet_atyha_test_hub(atyha_memory_hub* hub)
{
    test_hub = hub;
}

void ngnet_atyha_test_timeout(int ms)
{
    test_timeout = ms;
}

int ngnet_atyha_timeout(void)
{
    return test_timeout;
}

int ngnet_atyha_transport(atyha_transport* tr, atyha_ws_backend** ws, const char* relays, ngnet_atyha_relays_t* keep)
{
    memset(tr, 0, sizeof *tr);
    *ws = NULL;
    if (test_hub != NULL) {
        tr->bus_open = locked_open;
        tr->bus_user = test_hub;
        return 1;
    }
    *ws = atyha_libdatachannel_backend_create(NULL);
    if (*ws == NULL) {
        return 0;
    }
    tr->ws = *ws;
    int n  = 0;
    snprintf(keep->text, sizeof keep->text, "%s", relays != NULL ? relays : "");
    for (char* p = keep->text; *p && n < (int) (sizeof keep->urls / sizeof keep->urls[0]);) {
        p += strspn(p, " ,\t\r\n");
        if (!*p) {
            break;
        }
        size_t len = strcspn(p, " ,\t\r\n");
        keep->urls[n++] = p;
        if (p[len] == '\0') {
            break;
        }
        p[len] = '\0';
        p += len + 1;
    }
    if (n > 0) {
        tr->relays      = keep->urls;
        tr->relay_count = n;
    }
    return 1;
}

void ngnet_atyha_transport_free(atyha_ws_backend* ws)
{
    if (ws != NULL) {
        atyha_libdatachannel_backend_destroy(ws);
    }
}

/* ---- the host ---- */

const char* ngnet_join_code(void)
{
    return room_code;
}

ngnet_room_state_t ngnet_room_state(void)
{
    return room.host == NULL ? NGNET_ROOM_OFF : room.open ? NGNET_ROOM_OPEN : NGNET_ROOM_OPENING;
}

void ngnet_room_start(void)
{
    ngnet_room_stop();
    room_code[0]   = '\0';
    ngnet_cfg_t* c = ngnet_config();
    if (!c->join_code[0]) {
        return;
    }
    if (!p2p_code_norm(c->join_code, room.code, sizeof room.code)) {
        ngnet_warn("Room %s closed: a join code is eight letters and digits (like HK4M-7TRW)", c->join_code);
        return;
    }
    snprintf(room_code, sizeof room_code, "%s", room.code);
    if (ngnet_webrtc_port() == 0) {
        ngnet_warn("Room %s closed: WebRTC did not start", room.code);
        return;
    }
    atyha_transport tr;
    if (!ngnet_atyha_transport(&tr, &room.ws, c->relays, &room.relays)) {
        ngnet_warn("Room %s closed: no WebSocket for the relays", room.code);
        return;
    }

    /* the friend uses the same STUN and TURN servers as this side */
    ngnet_ice_t      list[NGNET_MAX_ICE];
    size_t           n_ice = ngnet_ice_list(list, NGNET_MAX_ICE);
    const char*      urls[NGNET_MAX_ICE];
    atyha_ice_server ice[NGNET_MAX_ICE];
    for (size_t i = 0; i < n_ice; i++) {
        urls[i]           = list[i].url;
        ice[i].urls       = &urls[i];
        ice[i].url_count  = 1;
        ice[i].username   = list[i].username[0] ? list[i].username : NULL;
        ice[i].credential = list[i].credential[0] ? list[i].credential : NULL;
    }

    /* what a friend sees before it joins: the match's name, map and mode */
    char name[96], map[48], mode[32], proto[32];
    ngnet_eff_name(name, sizeof name);
    ngnet_eff_map(map, sizeof map);
    ngnet_eff_mode(mode, sizeof mode);
    ngnet_eff_protocol(proto, sizeof proto);
    ngjb_t meta = {0};
    ngjb_raw(&meta, "{\"name\":");
    ngjb_str(&meta, name);
    ngjb_raw(&meta, ",\"map\":");
    ngjb_str(&meta, map);
    ngjb_raw(&meta, ",\"mode\":");
    ngjb_str(&meta, mode);
    ngjb_printf(&meta, ",\"max_players\":%d", ngnet_eff_max_players());
    if (proto[0]) {
        ngjb_raw(&meta, ",\"protocol\":");
        ngjb_str(&meta, proto);
    }
    ngjb_raw(&meta, "}");

    atyha_host_config config;
    memset(&config, 0, sizeof config);
    config.app       = c->room_app[0] ? c->room_app : NGNET_ROOM_APP;
    config.code      = room.code;
    config.password  = c->join_password;
    config.meta      = meta.p;
    config.ice       = n_ice > 0 ? ice : NULL;
    config.ice_count = (int) n_ice;
    config.transport = tr;
    room.host        = atyha_host_create(&config);
    ngjb_free(&meta);
    if (room.host == NULL) {
        ngnet_warn("Room %s closed: Atyha refused the room (app \"%s\")", room.code, config.app);
        ngnet_atyha_transport_free(room.ws);
        room.ws = NULL;
        return;
    }
    room.started = atyha_now_ms();
    ngnet_info("Room %s: opening on the public relays%s", room.code, c->join_password[0] ? " (with a password)" : "");
    ngnet_event("room", "action=start code=%s password=%d", room.code, c->join_password[0] != 0);
}

void ngnet_room_poll(void)
{
    if (room.host == NULL) {
        return;
    }
    atyha_event ev;
    while (atyha_host_poll(room.host, atyha_now_ms(), &ev)) {
        switch (ev.type) {
            case ATYHA_EV_OPEN:
                if (!room.open) {
                    char shown[16];
                    atyha_code_display(room.code, shown);
                    ngnet_info("Room %s open: friends join by its code %s", room.code, shown);
                    ngnet_event("room", "action=open code=%s", room.code);
                }
                room.open = 1;
                break;
            case ATYHA_EV_OFFER:
            {
                char id[96];
                snprintf(id, sizeof id, "%s%s", ROOM_OFFER_PREFIX, ev.attempt);
                ngnet_event("room", "action=offer attempt=%s", ev.attempt);
                /* no address yet: rtcsrv.c takes the friend's from ICE */
                ngnet_rtc_offer(id, ev.sdp, "");
                break;
            }
            case ATYHA_EV_LOG:
                ngnet_event("room", "action=log text=\"%s\"", ev.text != NULL ? ev.text : "");
                break;
            default:
                break;
        }
    }
    if (!room.open && !room.said_closed && atyha_now_ms() - room.started > ROOM_OPEN_WAIT_MS) {
        room.said_closed = 1;
        ngnet_warn("Room %s closed: no relay could be reached (still trying)", room.code);
        ngnet_event("room", "action=unreached code=%s", room.code);
    }
}

void ngnet_room_stop(void)
{
    if (room.host != NULL) {
        atyha_host_destroy(room.host);
    }
    ngnet_atyha_transport_free(room.ws);
    memset(&room, 0, sizeof room);
}

int ngnet_room_offer(const char* offer_id)
{
    return offer_id != NULL && strncmp(offer_id, ROOM_OFFER_PREFIX, sizeof ROOM_OFFER_PREFIX - 1) == 0;
}

void ngnet_room_answer(const char* offer_id, const char* sdp)
{
    if (room.host != NULL && ngnet_room_offer(offer_id)) {
        atyha_host_answer(room.host, offer_id + sizeof ROOM_OFFER_PREFIX - 1, sdp);
    }
}

void ngnet_room_reject(const char* offer_id, const char* reason)
{
    if (room.host != NULL && ngnet_room_offer(offer_id)) {
        atyha_host_reject(room.host, offer_id + sizeof ROOM_OFFER_PREFIX - 1, reason);
    }
}
