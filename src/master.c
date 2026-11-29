/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* The client of the master server (its README is the contract): signed
   announce every 30 s and on change, over IPv4 and IPv6, one long poll for
   WebRTC offers, answer/reject, leave on shutdown. Several masters at once.
   The HTTP is on worker threads (httpc.c); this file only runs on the tick. */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

#include "internal.h"

enum { LANE_ANNOUNCE = 1, LANE_POLL, LANE_ANSWER };

#define PERIOD_NS (30ULL * 1000000000ULL)
#define CHANGE_NS (5ULL * 1000000000ULL)
#define RETRY_NS  (5ULL * 1000000000ULL)
#define POLL_TIMEOUT_S 40

typedef struct
{
    char url[256];
    int  families; /* bit 0 IPv4, bit 1 IPv6 */
    struct
    {
        uint32_t call;
        uint64_t sent;
        int      listed;
        char     last_error[96];
        char     state[320];
    } fam[2];
    uint32_t poll_call;
    int      poll_family;
    uint64_t poll_after;
} master_t;

static struct
{
    int      on;
    uint16_t port;
    int      n;
    master_t m[NGNET_MAX_MASTERS];
    uint64_t hold_until;
    char     join_code[16];
    int      listed_any;
} M;

void ngnet_master_hold(unsigned ms)
{
    M.hold_until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
}

uint16_t ngnet_master_game_port(void)
{
    return M.port;
}

const char* ngnet_join_code(void)
{
    return M.join_code;
}

int ngnet_master_listed(void)
{
    return M.listed_any;
}

static void why_text(const nghttp_result_t* r, char* out, size_t size)
{
    if (r->status == 0) {
        snprintf(out, size, "%s", r->error);
        return;
    }
    ngj_t*      j   = r->body ? ngj_parse(r->body, strlen(r->body)) : NULL;
    const char* err = ngj_str(j, "error");
    if (err != NULL) {
        snprintf(out, size, "%ld %s", r->status, err);
    } else {
        snprintf(out, size, "%ld", r->status);
    }
    ngj_free(j);
    for (char* c = out; *c; c++) {
        if (*c == '"') {
            *c = '\'';
        }
    }
}

static void state_of(char* out, size_t size)
{
    char name[96], map[48], mode[32], proto[32];
    ngnet_eff_name(name, sizeof name);
    ngnet_eff_map(map, sizeof map);
    ngnet_eff_mode(mode, sizeof mode);
    ngnet_eff_protocol(proto, sizeof proto);
    snprintf(out, size, "%s|%s|%s|%s|%d|%d", name, map, mode, proto, ngnet_eff_players(), ngnet_eff_max_players());
}

static void post(master_t* m, int lane, int tag, const char* path, const char* body, int family, int timeout_s,
                 int abort_on_stop, uint32_t* call)
{
    char* env = ngnet_sign_body(body);
    uint32_t id = 0;
    if (env != NULL) {
        char url[320];
        snprintf(url, sizeof url, "%s%s", m->url, path);
        nghttp_req_t req = {lane, "POST", url, env, timeout_s, family, abort_on_stop, tag};
        id               = nghttp_submit(&req);
        free(env);
    } else {
        ngnet_error("master: could not sign a call");
    }
    if (call != NULL) {
        *call = id;
    }
}

static void announce(master_t* m, int mi, int f)
{
    ngnet_cfg_t* c = ngnet_config();
    char name[96], map[48], mode[32], proto[32];
    ngnet_eff_name(name, sizeof name);
    ngnet_eff_map(map, sizeof map);
    ngnet_eff_mode(mode, sizeof mode);
    ngnet_eff_protocol(proto, sizeof proto);
    int max = ngnet_eff_max_players(), cur = ngnet_eff_players();
    if (max > 255) {
        max = 255;
    }
    if (cur > max) {
        cur = max;
    }
    ngjb_t b = {0};
    ngjb_raw(&b, "{\"type\":\"announce\",\"name\":");
    ngjb_str(&b, name);
    ngjb_printf(&b, ",\"port\":%u,\"map\":", (unsigned) M.port);
    ngjb_str(&b, map);
    ngjb_raw(&b, ",\"mode\":");
    ngjb_str(&b, mode);
    if (proto[0]) {
        ngjb_raw(&b, ",\"protocol\":");
        ngjb_str(&b, proto);
    }
    ngjb_printf(&b, ",\"players_current\":%d,\"players_max\":%d", cur, max);
    if (c->country[0]) {
        ngjb_raw(&b, ",\"country\":");
        ngjb_str(&b, c->country);
    }
    uint16_t wp = ngnet_webrtc_port();
    ngjb_printf(&b, ",\"webrtc_port\":%u", (unsigned) wp);
    if (wp != 0 && ngnet_rtc_fingerprint()[0]) {
        ngjb_raw(&b, ",\"dtls_fingerprint\":");
        ngjb_str(&b, ngnet_rtc_fingerprint());
    }
    ngnet_ice_t ice[NGNET_MAX_ICE];
    size_t      n_ice = wp != 0 ? ngnet_ice_list(ice, NGNET_MAX_ICE) : 0;
    if (n_ice > 0) {
        ngjb_raw(&b, ",\"ice_servers\":[");
        for (size_t i = 0; i < n_ice; i++) {
            ngjb_raw(&b, i ? ",{\"urls\":" : "{\"urls\":");
            ngjb_str(&b, ice[i].url);
            if (ice[i].username[0]) {
                ngjb_raw(&b, ",\"username\":");
                ngjb_str(&b, ice[i].username);
            }
            if (ice[i].credential[0]) {
                ngjb_raw(&b, ",\"credential\":");
                ngjb_str(&b, ice[i].credential);
            }
            ngjb_raw(&b, "}");
        }
        ngjb_raw(&b, "]");
    }
    char* info = ngnet_build_info();
    if (info != NULL) {
        /* only a well formed object goes in: a broken one would fail the whole announce */
        ngj_t* j = ngj_parse(info, strlen(info));
        if (j != NULL && j->type == NGJ_OBJ) {
            ngjb_raw(&b, ",\"info\":");
            ngjb_raw(&b, info);
        }
        ngj_free(j);
        free(info);
    }
    if (c->join_code[0] && wp != 0) {
        ngjb_raw(&b, ",\"join_code\":");
        ngjb_str(&b, c->join_code);
        if (c->unlisted) {
            ngjb_raw(&b, ",\"unlisted\":true");
        }
    }
    ngjb_raw(&b, "}");
    post(m, LANE_ANNOUNCE, mi * 2 + f, "/v1/announce", b.p, f == 0 ? 4 : 6, 10, 0, &m->fam[f].call);
    m->fam[f].sent = ngnet_now_ns();
    ngjb_free(&b);
}

static void on_announced(master_t* m, int f, const nghttp_result_t* r)
{
    m->fam[f].call = 0;
    int fam        = f == 0 ? 4 : 6;
    if (r->status == 200) {
        ngj_t*      j  = r->body ? ngj_parse(r->body, strlen(r->body)) : NULL;
        const char* id = ngj_str(j, "identifier");
        if (!m->fam[f].listed) {
            ngnet_info("master %s: listed over IPv%d as %s", m->url, fam, id ? id : "?");
        }
        ngnet_event("master", "action=listed family=%d identifier=%s master=%s", fam, id ? id : "-", m->url);
        const char* code = ngj_str(j, "join_code");
        if (code != NULL && strlen(code) == 6) {
            snprintf(M.join_code, sizeof M.join_code, "%s", code);
            ngnet_info("Join code: %.3s-%.3s", code, code + 3);
            ngnet_event("master", "action=join_code code=%s", code);
        }
        const char* tk = ngj_str(j, "token_key");
        unsigned char raw[48];
        if (tk != NULL && strlen(tk) == 44 && EVP_DecodeBlock(raw, (const unsigned char*) tk, 44) == 33) {
            ngnet_token_key_set(raw);
        }
        ngj_free(j);
        m->fam[f].listed        = 1;
        m->fam[f].last_error[0] = '\0';
        return;
    }
    char why[96];
    why_text(r, why, sizeof why);
    m->fam[f].listed = 0;
    if (strcmp(why, m->fam[f].last_error) != 0) {
        ngnet_warn("master %s: announce over IPv%d failed: %s", m->url, fam, why);
        snprintf(m->fam[f].last_error, sizeof m->fam[f].last_error, "%s", why);
    }
    ngnet_event("master", "action=error call=announce family=%d why=\"%s\"", fam, why);
}

static void on_poll(master_t* m, int mi, const nghttp_result_t* r)
{
    m->poll_call = 0;
    if (r->status != 200) {
        char why[96];
        why_text(r, why, sizeof why);
        ngnet_event("master", "action=error call=poll family=%d why=\"%s\"", m->poll_family, why);
        m->poll_after = ngnet_now_ns() + RETRY_NS;
        return;
    }
    ngj_t*       j      = r->body ? ngj_parse(r->body, strlen(r->body)) : NULL;
    const ngj_t* offers = ngj_get(j, "offers");
    for (size_t k = 0; k < ngj_count(offers); k++) {
        const ngj_t* o   = ngj_at(offers, k);
        const char*  id  = ngj_str(o, "id");
        const char*  sdp = ngj_str(o, "sdp");
        const char*  ip  = ngj_str(o, "ip");
        if (id != NULL && sdp != NULL) {
            ngnet_rtc_offer(mi, m->poll_family, id, sdp, ip != NULL ? ip : "");
        }
    }
    ngj_free(j);
}

static void offer_call(int mi, int family, const char* offer_id, const char* type, const char* key, const char* value)
{
    if (!M.on || mi < 0 || mi >= M.n) {
        return;
    }
    ngjb_t b = {0};
    ngjb_printf(&b, "{\"type\":\"%s\",\"offer\":", type);
    ngjb_str(&b, offer_id);
    ngjb_printf(&b, ",\"%s\":", key);
    ngjb_str(&b, value);
    ngjb_raw(&b, "}");
    uint32_t id;
    post(&M.m[mi], LANE_ANSWER, mi, "/v1/answer", b.p, family, 8, 0, &id);
    if (id == 0) {
        ngnet_event("master", "action=error call=%s why=queue_full", type);
    }
    ngjb_free(&b);
}

void ngnet_master_answer(int mi, int family, const char* offer_id, const char* sdp)
{
    offer_call(mi, family, offer_id, "answer", "sdp", sdp);
}

void ngnet_master_reject(int mi, int family, const char* offer_id, const char* reason)
{
    offer_call(mi, family, offer_id, "reject", "reason", reason);
}

void ngnet_master_start(uint16_t game_port)
{
    uint64_t hold = M.hold_until; /* the wait for a classic announce survives the reset */
    memset(&M, 0, sizeof M);
    M.hold_until = hold;
    M.port       = game_port;
    ngnet_cfg_t* c = ngnet_config();
    if (c->off) {
        return;
    }
    if (c->join_code[0] == '\0' && c->unlisted) {
        ngnet_info("master: not listed (unlisted without a join code)");
        return;
    }
    for (int i = 0; i < c->n_masters; i++) {
        master_t* m = &M.m[M.n];
        snprintf(m->url, sizeof m->url, "%s", c->masters[i]);
        if (strncmp(m->url, "https://", 8) != 0 && strncmp(m->url, "http://", 7) != 0) {
            ngnet_warn("master: url %s is not http(s)://: skipped", m->url);
            continue;
        }
        /* an address in the url is reached over its own family only */
        m->families = 3;
        const char* h = strstr(m->url, "://") + 3;
        if (*h == '[') {
            m->families = 2;
        } else {
            char host[128];
            size_t n = strcspn(h, ":/");
            snprintf(host, sizeof host, "%.*s", (int) (n < sizeof host ? n : sizeof host - 1), h);
            unsigned char a4[4];
            if (inet_pton(AF_INET, host, a4) == 1) {
                m->families = 1;
            }
        }
        if (!c->ipv6) {
            m->families &= 1; /* IPv4 only unless ipv6 = 1 */
            if (m->families == 0) {
                ngnet_warn("master: %s is IPv6 only and ipv6 is off: skipped", m->url);
                continue;
            }
        }
        M.n++;
    }
    if (M.n == 0) {
        ngnet_info("master: not listed (no master configured)");
        return;
    }
    if (!ngnet_key_open()) {
        ngnet_warn("master: no server key: not listed");
        return;
    }
    M.on = 1;
    ngnet_info("Announcing to %d master server(s) (key %s)", M.n, ngnet_public_key());
}

void ngnet_master_tick(void)
{
    if (!M.on) {
        return;
    }
    nghttp_result_t r;
    for (int mi = 0; mi < M.n; mi++) {
        (void) mi;
    }
    while (nghttp_take(LANE_ANNOUNCE, &r)) {
        int mi = r.tag / 2, f = r.tag % 2;
        if (mi < M.n && r.id == M.m[mi].fam[f].call) {
            on_announced(&M.m[mi], f, &r);
        }
        free(r.body);
    }
    while (nghttp_take(LANE_POLL, &r)) {
        if (r.tag < M.n && r.id == M.m[r.tag].poll_call) {
            on_poll(&M.m[r.tag], r.tag, &r);
        }
        free(r.body);
    }
    while (nghttp_take(LANE_ANSWER, &r)) {
        if (r.status != 200) {
            char why[96];
            why_text(&r, why, sizeof why);
            ngnet_event("master", "action=error call=answer why=\"%s\"", why);
        }
        free(r.body);
    }
    uint64_t now = ngnet_now_ns();
    M.listed_any = 0;
    for (int mi = 0; mi < M.n; mi++) {
        M.listed_any |= M.m[mi].fam[0].listed | M.m[mi].fam[1].listed;
    }
    if (now < M.hold_until) {
        return;
    }
    char state[320];
    state_of(state, sizeof state);
    for (int mi = 0; mi < M.n; mi++) {
        master_t* m = &M.m[mi];
        for (int f = 0; f < 2; f++) {
            if (m->fam[f].call != 0 || !(m->families & (1 << f))) {
                continue;
            }
            uint64_t since   = now - m->fam[f].sent;
            int      changed = strcmp(state, m->fam[f].state) != 0;
            if (m->fam[f].sent == 0 || since >= PERIOD_NS || (changed && since >= CHANGE_NS)) {
                announce(m, mi, f);
                snprintf(m->fam[f].state, sizeof m->fam[f].state, "%s", state);
            }
        }
        if (ngnet_webrtc_port() != 0 && m->poll_call == 0 && now >= m->poll_after &&
            (m->fam[0].listed || m->fam[1].listed))
        {
            m->poll_family = m->fam[0].listed ? 4 : 6;
            post(m, LANE_POLL, mi, "/v1/poll", "{\"type\":\"poll\"}", m->poll_family, POLL_TIMEOUT_S, 1, &m->poll_call);
            if (m->poll_call == 0) {
                m->poll_after = now + RETRY_NS;
            }
        }
    }
}

void ngnet_master_stop(void)
{
    if (!M.on) {
        return;
    }
    uint32_t calls[NGNET_MAX_MASTERS][2];
    memset(calls, 0, sizeof calls);
    nghttp_stop(); /* the long polls end now */
    for (int mi = 0; mi < M.n; mi++) {
        for (int f = 0; f < 2; f++) {
            if (M.m[mi].fam[f].listed) {
                post(&M.m[mi], LANE_ANNOUNCE, 100 + mi * 2 + f, "/v1/announce", "{\"type\":\"leave\"}", f == 0 ? 4 : 6, 3, 0,
                     &calls[mi][f]);
            }
        }
    }
    uint64_t until = ngnet_now_ns() + 3000000000ULL;
    for (;;) {
        int waiting = 0;
        nghttp_result_t r;
        while (nghttp_take(LANE_ANNOUNCE, &r)) {
            for (int mi = 0; mi < M.n; mi++) {
                for (int f = 0; f < 2; f++) {
                    if (calls[mi][f] != 0 && r.id == calls[mi][f]) {
                        calls[mi][f] = 0;
                        if (r.status == 200) {
                            ngnet_event("master", "action=left family=%d master=%s", f == 0 ? 4 : 6, M.m[mi].url);
                        } else {
                            ngnet_event("master", "action=error call=leave family=%d status=%ld", f == 0 ? 4 : 6, r.status);
                        }
                    }
                }
            }
            free(r.body);
        }
        for (int mi = 0; mi < M.n; mi++) {
            waiting |= calls[mi][0] != 0 || calls[mi][1] != 0;
        }
        if (!waiting || ngnet_now_ns() > until) {
            break;
        }
        ngnet_sleep_ms(10);
    }
    nghttp_drain(500);
    M.on = 0;
    ngnet_key_close();
}
