/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* ngnet_set(): the library's configuration without a file of its own, the
   NGNET_<KEY> environment, and what the program says at runtime. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <arpa/inet.h>

#include "internal.h"

static ngnet_cfg_t g = {
    .stun = "stun:stun.l.google.com:19302",
    .webrtc_port = 0,
    .players_current = -1,
    .players_max = -1,
};
static int masters_set; /* ngnet_set("master") was called: the default is gone */
static int (*players_fn)(void);

void ngnet_players_hook(int (*fn)(void))
{
    players_fn = fn;
}

/* ---- utilities ---- */

void ngnet_clip_utf8(char* dst, size_t dst_size, const char* src, size_t max)
{
    if (dst_size == 0) {
        return;
    }
    size_t n = src != NULL ? strlen(src) : 0;
    if (n > max) {
        n = max;
    }
    if (n > dst_size - 1) {
        n = dst_size - 1;
    }
    /* do not cut a sequence: back to the start of the character cut */
    if (src != NULL && n > 0 && src[n] != '\0') {
        size_t k = n;
        while (k > 0 && ((unsigned char) src[k] & 0xC0) == 0x80) {
            k--;
        }
        n = k;
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

void ngnet_clean_label(char* dst, size_t dst_size, const char* src, const char* def)
{
    size_t n = 0;
    for (; src != NULL && *src && n < 16 && n + 1 < dst_size; src++) {
        unsigned char c = (unsigned char) *src;
        dst[n++]        = (isalnum(c) && c < 128) || c == '.' || c == '_' || c == '-' ? (char) c : '_';
    }
    dst[n] = '\0';
    if (n == 0 && def != NULL) {
        snprintf(dst, dst_size, "%s", def);
    }
}

uint64_t ngnet_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

uint64_t ngnet_unix_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t) ts.tv_sec * 1000ULL + (uint64_t) ts.tv_nsec / 1000000ULL;
}

void ngnet_sleep_ms(unsigned ms)
{
    struct timespec ts = {ms / 1000, (long) (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

uint32_t conn_key_of(const char* address)
{
    uint8_t a6[16];
    uint8_t a4[4];
    if (inet_pton(AF_INET, address, a4) == 1) {
        return ((uint32_t) a4[0] << 24) | ((uint32_t) a4[1] << 16) | ((uint32_t) a4[2] << 8) | (uint32_t) a4[3];
    }
    if (inet_pton(AF_INET6, address, a6) != 1) {
        return 0;
    }
    uint32_t h = 2166136261u; /* FNV-1a over the /64 */
    for (int i = 0; i < 8; i++) {
        h = (h ^ a6[i]) * 16777619u;
    }
    return h;
}

int conn_ipv6_prefix(const char* address, char* out, size_t size)
{
    uint8_t a6[16];
    char    text[INET6_ADDRSTRLEN];
    if (address == NULL || inet_pton(AF_INET6, address, a6) != 1) {
        return 0;
    }
    static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    if (memcmp(a6, mapped, sizeof mapped) == 0) {
        return 0;
    }
    memset(a6 + 8, 0, 8);
    if (inet_ntop(AF_INET6, a6, text, sizeof text) == NULL) {
        return 0;
    }
    snprintf(out, size, "%s/64", text);
    return 1;
}

/* ---- ngnet_set ---- */

static void cp(char* dst, size_t size, const char* v)
{
    snprintf(dst, size, "%s", v != NULL ? v : "");
}

static void add_master(const char* url)
{
    size_t n = strlen(url);
    while (n > 0 && url[n - 1] == '/') {
        n--;
    }
    if (n == 0 || (n == 1 && url[0] == '-')) {
        return;
    }
    if (n >= sizeof g.masters[0]) {
        return;
    }
    for (int i = 0; i < g.n_masters; i++) {
        if (strlen(g.masters[i]) == n && !strncmp(g.masters[i], url, n)) {
            return;
        }
    }
    if (g.n_masters < NGNET_MAX_MASTERS) {
        memcpy(g.masters[g.n_masters], url, n);
        g.masters[g.n_masters][n] = '\0';
        g.n_masters++;
    }
}

static void masters_list(const char* text)
{
    g.n_masters = 0;
    while (*text) {
        size_t n = strcspn(text, " ,\t\r\n");
        if (n > 0) {
            char one[256];
            snprintf(one, sizeof one, "%.*s", (int) (n < sizeof one ? n : sizeof one - 1), text);
            add_master(one);
        }
        text += n;
        text += strspn(text, " ,\t\r\n");
    }
}

static const char* const keys[] = {"off", "webrtc", "webrtc_port", "master", "stun", "turn", "turn_username",
                                   "turn_credential", "name", "map", "mode", "protocol", "max_players", "country",
                                   "key_file", "cert_file", "port", "join_code", "unlisted", "bind", "ipv6",
                                   "join_password", "room_app", "relays", NULL};

static int apply(const char* key, const char* value, int from_env)
{
    if (!strcmp(key, "off")) {
        g.off = atoi(value) != 0 || !strcmp(value, "true");
    } else if (!strcmp(key, "webrtc")) {
        g.webrtc_off = atoi(value) == 0 && strcmp(value, "true") != 0 && strcmp(value, "on") != 0;
        g.webrtc_on  = !g.webrtc_off;
    } else if (!strcmp(key, "ipv6")) {
        g.ipv6 = atoi(value) != 0 || !strcmp(value, "true") || !strcmp(value, "on");
    } else if (!strcmp(key, "webrtc_port")) {
        g.webrtc_port = atoi(value);
    } else if (!strcmp(key, "port")) {
        g.port = atoi(value);
    } else if (!strcmp(key, "master")) {
        if (from_env) {
            masters_list(value);
        } else {
            if (!masters_set) {
                g.n_masters = 0;
                masters_set = 1;
            }
            add_master(value);
        }
    } else if (!strcmp(key, "stun")) {
        cp(g.stun, sizeof g.stun, value);
    } else if (!strcmp(key, "turn")) {
        cp(g.turn, sizeof g.turn, value);
    } else if (!strcmp(key, "turn_username")) {
        cp(g.turn_username, sizeof g.turn_username, value);
    } else if (!strcmp(key, "turn_credential")) {
        cp(g.turn_credential, sizeof g.turn_credential, value);
    } else if (!strcmp(key, "name")) {
        ngnet_clip_utf8(g.name, sizeof g.name, value, 64);
    } else if (!strcmp(key, "map")) {
        ngnet_clip_utf8(g.map, sizeof g.map, value, 32);
    } else if (!strcmp(key, "mode")) {
        ngnet_clip_utf8(g.mode, sizeof g.mode, value, 16);
    } else if (!strcmp(key, "protocol")) {
        ngnet_clean_label(g.protocol, sizeof g.protocol, value, "");
    } else if (!strcmp(key, "max_players")) {
        g.max_players = atoi(value);
    } else if (!strcmp(key, "country")) {
        ngnet_clip_utf8(g.country, sizeof g.country, value, 3);
    } else if (!strcmp(key, "key_file")) {
        cp(g.key_file, sizeof g.key_file, value);
    } else if (!strcmp(key, "cert_file")) {
        cp(g.cert_file, sizeof g.cert_file, value);
    } else if (!strcmp(key, "join_code")) {
        cp(g.join_code, sizeof g.join_code, value);
    } else if (!strcmp(key, "join_password")) {
        cp(g.join_password, sizeof g.join_password, value);
    } else if (!strcmp(key, "room_app")) {
        cp(g.room_app, sizeof g.room_app, value);
    } else if (!strcmp(key, "relays")) {
        cp(g.relays, sizeof g.relays, value);
    } else if (!strcmp(key, "bind")) {
        cp(g.bind_address, sizeof g.bind_address, value);
    } else if (!strcmp(key, "unlisted")) {
        g.unlisted = atoi(value) != 0 || !strcmp(value, "true") || !strcmp(value, "on");
    } else {
        return -1;
    }
    return 0;
}

int ngnet_set(const char* key, const char* value)
{
    if (key == NULL) {
        return -1;
    }
    for (int i = 0; keys[i]; i++) {
        if (!strcmp(keys[i], key)) {
            return apply(key, value != NULL ? value : "", 0);
        }
    }
    return -1;
}

static void env_pass(void)
{
    for (int i = 0; keys[i]; i++) {
        char name[48] = "NGNET_";
        size_t n      = 6;
        for (const char* k = keys[i]; *k && n < sizeof name - 1; k++) {
            name[n++] = (char) toupper((unsigned char) *k);
        }
        name[n]         = '\0';
        const char* env = getenv(name);
        if (env != NULL) {
            apply(keys[i], env, 1);
        }
    }
}

ngnet_cfg_t* ngnet_config(void)
{
    env_pass();
    if (g.n_masters == 0 && !masters_set) {
        add_master(NGNET_DEFAULT_MASTER);
    }
    /* key_file and cert_file empty: the key and the certificate live in
       memory (a new row id and fingerprint at every start) */
    return &g;
}

const char* ngnet_get(const char* key)
{
    static char buf[2048];
    ngnet_cfg_t* c = ngnet_config();
    if (key == NULL) {
        return NULL;
    }
    if (!strcmp(key, "master")) {
        buf[0] = 0;
        for (int i = 0; i < c->n_masters; i++) {
            snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "%s%s", i ? " " : "", c->masters[i]);
        }
        return buf;
    }
    if (!strcmp(key, "off")) {
        return c->off ? "1" : "0";
    }
    if (!strcmp(key, "webrtc")) {
        return c->webrtc_off ? "0" : "1";
    }
    if (!strcmp(key, "ipv6")) {
        return c->ipv6 ? "1" : "0";
    }
    if (!strcmp(key, "webrtc_port") || !strcmp(key, "port") || !strcmp(key, "max_players") ||
        !strcmp(key, "unlisted"))
    {
        int v = !strcmp(key, "webrtc_port") ? c->webrtc_port : !strcmp(key, "port") ? c->port
              : !strcmp(key, "unlisted") ? c->unlisted : c->max_players;
        snprintf(buf, sizeof buf, "%d", v);
        return v ? buf : NULL;
    }
    const char* v = !strcmp(key, "stun") ? c->stun : !strcmp(key, "turn") ? c->turn
                  : !strcmp(key, "turn_username") ? c->turn_username : !strcmp(key, "turn_credential") ? c->turn_credential
                  : !strcmp(key, "name") ? c->name : !strcmp(key, "map") ? c->map : !strcmp(key, "mode") ? c->mode
                  : !strcmp(key, "protocol") ? c->protocol : !strcmp(key, "country") ? c->country
                  : !strcmp(key, "key_file") ? c->key_file : !strcmp(key, "cert_file") ? c->cert_file
                  : !strcmp(key, "join_code") ? c->join_code : !strcmp(key, "bind") ? c->bind_address
                  : !strcmp(key, "join_password") ? c->join_password : !strcmp(key, "relays") ? c->relays : NULL;
    if (!strcmp(key, "room_app")) {
        return c->room_app[0] ? c->room_app : NGNET_ROOM_APP;
    }
    return v != NULL && *v ? v : NULL;
}

/* ---- runtime info ---- */

void ngnet_set_info(const ngnet_info_t* i)
{
    if (i == NULL) {
        return;
    }
    if (i->name) {
        ngnet_clip_utf8(g.info_name, sizeof g.info_name, i->name, 64);
    }
    if (i->map) {
        ngnet_clip_utf8(g.info_map, sizeof g.info_map, i->map, 32);
    }
    if (i->mode) {
        ngnet_clip_utf8(g.info_mode, sizeof g.info_mode, i->mode, 16);
    }
    if (i->protocol) {
        ngnet_clean_label(g.info_protocol, sizeof g.info_protocol, i->protocol, "");
    }
    if (i->players_current >= 0) {
        g.players_current = i->players_current;
    }
    if (i->players_max >= 0) {
        g.players_max = i->players_max;
    }
    if (i->info_json) {
        cp(g.info_json, sizeof g.info_json, i->info_json);
    }
}

static void eff(char* out, size_t n, const char* a, const char* b, const char* c, const char* def, size_t max)
{
    const char* v = a && *a ? a : b && *b ? b : c && *c ? c : def;
    ngnet_clip_utf8(out, n, v, max);
}

void ngnet_eff_name(char* out, size_t n)
{
    eff(out, n, g.name, g.info_name, g.sniffed.name, "ngnet server", 64);
}
void ngnet_eff_map(char* out, size_t n)
{
    eff(out, n, g.map, g.info_map, g.sniffed.map, "", 32);
}
void ngnet_eff_mode(char* out, size_t n)
{
    eff(out, n, g.mode, g.info_mode, g.sniffed.mode, "", 16);
}
void ngnet_eff_protocol(char* out, size_t n)
{
    eff(out, n, g.protocol, g.info_protocol, g.sniffed.seen ? "0.75" : "", "", 16);
}
int ngnet_set_max_players(void)
{
    return g.max_players > 0 ? g.max_players : g.players_max >= 0 ? g.players_max : -1;
}
int ngnet_eff_max_players(void)
{
    if (g.max_players > 0) {
        return g.max_players;
    }
    if (g.players_max >= 0) {
        return g.players_max;
    }
    if (g.sniffed.seen && g.sniffed.max_players > 0) {
        return g.sniffed.max_players;
    }
    return 32;
}
int ngnet_eff_players(void)
{
    int n = g.players_current >= 0 ? g.players_current
          : g.sniffed.seen        ? g.sniffed.players
          : players_fn != NULL    ? players_fn() : 0;
    int max = ngnet_eff_max_players();
    return n < 0 ? 0 : n > max ? max : n;
}

char* ngnet_build_info(void)
{
    if (g.info_json[0]) {
        return strdup(g.info_json);
    }
    char name[96], map[48], mode[32], proto[32];
    ngnet_eff_name(name, sizeof name);
    ngnet_eff_map(map, sizeof map);
    ngnet_eff_mode(mode, sizeof mode);
    ngnet_eff_protocol(proto, sizeof proto);
    ngjb_t b = {0};
    ngjb_raw(&b, "{\"kind\":\"info\",\"name\":");
    ngjb_str(&b, name);
    ngjb_raw(&b, ",\"map\":");
    ngjb_str(&b, map);
    ngjb_raw(&b, ",\"game_mode\":");
    ngjb_str(&b, mode);
    if (proto[0]) {
        ngjb_raw(&b, ",\"protocol\":");
        ngjb_str(&b, proto);
    }
    ngjb_printf(&b, ",\"players_current\":%d,\"players_max\":%d,\"package\":\"ngnet\"}", ngnet_eff_players(),
                ngnet_eff_max_players());
    return b.p; /* ownership to the caller */
}

static void ice_add(ngnet_ice_t* out, size_t* n, size_t max, const char* scheme, const char* csv, int turn)
{
    while (csv != NULL && *csv) {
        const char* comma = strchr(csv, ',');
        size_t      len   = comma ? (size_t) (comma - csv) : strlen(csv);
        const char* item  = csv;
        while (len > 0 && (*item == ' ' || *item == '\t')) {
            item++;
            len--;
        }
        while (len > 0 && (item[len - 1] == ' ' || item[len - 1] == '\t')) {
            len--;
        }
        if (len > 0 && *n < max) {
            ngnet_ice_t* e = &out[*n];
            int has = !strncmp(item, "stun:", 5) || !strncmp(item, "stuns:", 6) || !strncmp(item, "turn:", 5) ||
                      !strncmp(item, "turns:", 6);
            int w = has ? snprintf(e->url, sizeof e->url, "%.*s", (int) len, item)
                        : snprintf(e->url, sizeof e->url, "%s:%.*s", scheme, (int) len, item);
            if (w > 0 && (size_t) w < sizeof e->url) {
                e->username[0] = e->credential[0] = '\0';
                if (turn || !strncmp(e->url, "turn", 4)) {
                    cp(e->username, sizeof e->username, g.turn_username);
                    cp(e->credential, sizeof e->credential, g.turn_credential);
                }
                (*n)++;
            }
        }
        csv = comma ? comma + 1 : NULL;
    }
}

size_t ngnet_ice_list(ngnet_ice_t* out, size_t max)
{
    ngnet_config();
    size_t n = 0;
    ice_add(out, &n, max, "stun", g.stun, 0);
    ice_add(out, &n, max, "turn", g.turn, 1);
    return n;
}
