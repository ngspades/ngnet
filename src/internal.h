/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_INTERNAL_H
#define NGNET_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ngnet/ngnet.h"

/* ---- a small JSON reader and writer (no dependency) ---- */
enum { NGJ_NULL, NGJ_BOOL, NGJ_NUM, NGJ_STR, NGJ_ARR, NGJ_OBJ };
typedef struct ngj
{
    int         type;
    char*       str; /* NGJ_STR: decoded; members: the key lives in `key` */
    double      num; /* NGJ_NUM; NGJ_BOOL 0/1 */
    char*       key;
    const char* raw; /* the value's text in the source (not NUL ended) */
    size_t      rawlen;
    struct ngj *child, *next;
} ngj_t;
ngj_t*      ngj_parse(const char* text, size_t len);
void        ngj_free(ngj_t* j);
const ngj_t* ngj_get(const ngj_t* obj, const char* key);
const char* ngj_str(const ngj_t* obj, const char* key); /* NULL when absent or not a string */
double      ngj_num(const ngj_t* obj, const char* key, double def);
int         ngj_bool(const ngj_t* obj, const char* key, int def);
size_t      ngj_count(const ngj_t* arr);
const ngj_t* ngj_at(const ngj_t* arr, size_t i);

typedef struct
{
    char*  p;
    size_t len, cap;
} ngjb_t;
void ngjb_raw(ngjb_t* b, const char* s);
void ngjb_str(ngjb_t* b, const char* s); /* quoted and escaped */
void ngjb_printf(ngjb_t* b, const char* fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 2, 3)))
#endif
    ;
void ngjb_free(ngjb_t* b);

/* ---- text helpers ---- */
/* copies at most max bytes of src into dst, never cutting a UTF-8 sequence; NUL ended */
void ngnet_clip_utf8(char* dst, size_t dst_size, const char* src, size_t max);
/* a protocol label the master takes: [0-9A-Za-z._-]{1,16}; others are replaced by '_'; empty gives def */
void ngnet_clean_label(char* dst, size_t dst_size, const char* src, const char* def);
uint64_t ngnet_now_ns(void);   /* monotonic */
uint64_t ngnet_unix_ms(void);  /* wall clock */
void     ngnet_sleep_ms(unsigned ms);

/* ---- the configuration ---- */
#define NGNET_MAX_MASTERS 8
#define NGNET_MAX_ICE     8
/* the announce's info object (a game lists its players in it); the master takes 256 KB a call */
#define NGNET_INFO_MAX    32768
typedef struct ngnet_ice
{
    char url[256];
    char username[128];
    char credential[128];
} ngnet_ice_t;
typedef struct ngnet_cfg
{
    int      off;
    int      webrtc_off;  /* "webrtc" = 0: no browsers, the announce stays */
    int      webrtc_on;   /* "webrtc" = 1 said explicitly: the ENet shim only acts then (opt-in) */
    int      ipv6;        /* "ipv6" = 1: browsers and the announce over IPv6 too; default IPv4 only */
    int      webrtc_port; /* 0: game port + 1 */
    int      port;        /* 0: from the server start */
    int      n_masters;
    char     masters[NGNET_MAX_MASTERS][256];
    char     stun[512], turn[512], turn_username[128], turn_credential[128];
    char     name[96], map[48], mode[32], protocol[32], country[8];
    char     key_file[512], cert_file[512], join_code[32], bind_address[64];
    char     join_password[256]; /* the room's password, "" none */
    char     room_app[72];       /* Atyha's app id of the room, "" (default) NGNET_ROOM_APP */
    char     relays[1024];       /* the room's relays, wss URLs separated by spaces; "" Atyha's default list */
    int      max_players;
    int      unlisted;           /* never announced to a master */
    /* what a classic 0.75 announce said (the sniffer); the explicit settings win */
    struct
    {
        int  seen;
        int  max_players, players;
        char name[96], map[48], mode[32];
    } sniffed;
    /* what ngnet_set_info gave */
    int  players_current, players_max;
    char info_json[4096];
    char info_name[96], info_map[48], info_mode[32], info_protocol[32];
} ngnet_cfg_t;
ngnet_cfg_t* ngnet_config(void); /* environment applied on every call */
/* the effective strings */
void ngnet_eff_name(char* out, size_t n);
void ngnet_eff_map(char* out, size_t n);
void ngnet_eff_mode(char* out, size_t n);
void ngnet_eff_protocol(char* out, size_t n);
int  ngnet_eff_max_players(void);
/* the limit the operator set (max_players, or players_max in the info), -1 when none */
int  ngnet_set_max_players(void);
int  ngnet_eff_players(void);
/* the HELLOINFO / announce info object, malloc'd */
char* ngnet_build_info(void);
/* the ICE list from stun/turn */
size_t ngnet_ice_list(ngnet_ice_t* out, size_t max);
void   ngnet_players_hook(int (*fn)(void)); /* the shim's live player count */

/* ---- signing ---- */
/* a new file for a secret, created 0600 (open's mode: no chmod call, no window
   where it is readable); NULL when it cannot be created */
FILE* ngnet_fopen_private(const char* path);
int         ngnet_key_open(void); /* loads or makes the key; 1 ok */
void        ngnet_key_close(void);
int         ngnet_b64(const unsigned char* in, size_t len, char* out, size_t size);

/* ---- HTTP on worker threads (libcurl) ---- */
typedef struct nghttp_req
{
    int         lane; /* the caller's number */
    const char* method;
    const char* url;
    const char* body; /* JSON, may be NULL */
    int         timeout_s;
    int         family; /* 0 any, 4, 6 */
    int         abort_on_stop;
    int         tag;
} nghttp_req_t;
typedef struct nghttp_result
{
    uint32_t id;
    int      lane, tag;
    long     status; /* 0: no answer (error says why) */
    char*    body;   /* malloc'd, NUL ended */
    char     error[96];
} nghttp_result_t;
uint32_t nghttp_submit(const nghttp_req_t* req);
int      nghttp_take(int lane, nghttp_result_t* out);
void     nghttp_stop(void); /* aborts the long calls */
void     nghttp_drain(unsigned ms); /* waits for the calls in flight */
/* blocking GET/POST for the client side (call from your own thread) */
long nghttp_sync(const char* method, const char* url, const char* body, int timeout_s, char** out_body, char* err,
                 size_t err_size, volatile int* cancel);

/* ---- master client ---- */
void ngnet_master_start(uint16_t game_port);
void ngnet_master_tick(void);
void ngnet_master_stop(void);


/* ---- WebRTC server ---- */
int  ngnet_rtc_start(uint16_t game_port, const ngnet_server_events_t* ev);
void ngnet_rtc_poll(void);
void ngnet_rtc_stop(void);
/* an offer to answer: from the room (offer_id ROOM_OFFER_PREFIX..., ip "" until ICE finds it), answered
   through it; any other id is a test's, answered through the answer hook */
void ngnet_rtc_offer(const char* offer_id, const char* sdp, const char* ip);
const char* ngnet_rtc_fingerprint(void);
int  ngnet_rtc_active(void);
/* test hook: a fake peer that never touches libdatachannel; returns the conn */
conn_t* ngnet_rtc_test_peer(const char* ip, uint32_t connect_data);
int     ngnet_rtc_test_gate(const char* ip, const char** why);
void    ngnet_rtc_test_message(conn_t* conn, uint8_t channel, const uint8_t* data, size_t len);
void    ngnet_rtc_test_close(conn_t* conn);
size_t  ngnet_rtc_test_sent(conn_t* conn, uint8_t* out, size_t size, int* channel, int* text); /* pops one sent message */


void ngnet_token_key_set(const unsigned char* k);
/* the announce waits until this many ms from now (the shim gives a classic announce time to be seen) */
void ngnet_master_hold(unsigned ms);
uint16_t ngnet_master_game_port(void);

void ngnet_rtc_set_answer_hook(void (*fn)(const char* offer_id, const char* sdp)); /* tests: offers not the room's */

/* ---- the room (room.c, Atyha): a join code's friends find the match on public relays ---- */
#define ROOM_OFFER_PREFIX "room:"
void ngnet_room_start(void); /* after ngnet_rtc_start */
void ngnet_room_poll(void);
void ngnet_room_stop(void);  /* before ngnet_rtc_stop (its WebSocket is libdatachannel's) */
int  ngnet_room_offer(const char* offer_id); /* 1 when the id is the room's */
void ngnet_room_answer(const char* offer_id, const char* sdp);
void ngnet_room_reject(const char* offer_id, const char* reason);

#if !defined(NGNET_NO_WEBRTC) && !defined(__EMSCRIPTEN__)
#include <atyha.h>
/* Atyha's transport for a room or a join: Nostr over libdatachannel's WebSocket (*ws made here, freed with
   ngnet_atyha_transport_free), the relays given (space separated; NULL or "": Atyha's own), or the test bus
   (ngnet_atyha_test_hub). relay_text keeps the URLs' storage alive: as long as the transport */
typedef struct ngnet_atyha_relays
{
    char        text[1024];
    const char* urls[16];
} ngnet_atyha_relays_t;
int  ngnet_atyha_transport(atyha_transport* tr, atyha_ws_backend** ws, const char* relays, ngnet_atyha_relays_t* keep);
void ngnet_atyha_transport_free(atyha_ws_backend* ws);
/* tests: every room and join of this process goes through this in-memory hub (atyha_memory_hub_create) instead of
   the relays, under a lock (the joiner polls on its own thread); NULL back to the relays */
void ngnet_atyha_test_hub(atyha_memory_hub* hub);
/* tests: a joiner's deadlines (Atyha's timeout_ms), 0 its default */
void ngnet_atyha_test_timeout(int ms);
int  ngnet_atyha_timeout(void);
#endif

#endif
