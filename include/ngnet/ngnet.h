/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_NGNET_H
#define NGNET_NGNET_H

/*
 * ngnet, the server side API: configuration, the WebRTC transport for
 * browsers (WebRTC direct for a listed server, offers from the match's room
 * for a join code), the room on public relays (Atyha), and the client of the
 * master server (a list only: it carries no signalling). Generic: it carries
 * bytes, it knows no game protocol. The
 * connect data (a uint32) is opaque: it is whatever the client sent in ENet's
 * connect data or in the DataChannel's "connect <n>" line.
 *
 * Threading: everything here is called from ONE thread (the program's tick).
 * HTTP and libdatachannel run on threads of their own and only queue; their
 * results reach the program as callbacks from ngnet_service().
 *
 * Two ways to use it:
 *  - the ENet shim (ngnet/enet.h): no code at all, see docs/ and README.md;
 *  - this API: ngnet_server_start(), then ngnet_service() every tick.
 */

#include <stddef.h>
#include <stdint.h>

#include "ngnet/conn.h"
#include "ngnet/host.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- configuration (no file of its own) ----
 *
 * Keys (each also read from the environment as NGNET_<KEY upper case>, which
 * wins over ngnet_set):
 *   off            "1": the library does nothing (no WebRTC, no announce)
 *   webrtc         "1": the opt-in of the ENet shim (ngnet/enet.h): without it a program compiled
 *                  with the shim is plain ENet (no thread, no socket, no announce, no intercept).
 *                  "0": no browsers (no WebRTC port); the announce stays. The native API
 *                  (ngnet_server_start) is on unless "0": calling it is the opt-in
 *   ipv6           "1": WebRTC direct joins from IPv6 addresses are taken and the announce goes
 *                  over IPv6 too. Default IPv4 only: an IPv6 direct join is refused ("this server
 *                  takes IPv4 players only"). A room's friend comes over whatever path ICE found
 *   webrtc_port    UDP port of every browser (ICE UDP mux); default game port + 1
 *   master         URL of a master server; repeatable (each call adds one,
 *                  the first replaces the default); "" or "-" lists on none.
 *                  The environment value is a list separated by spaces or commas.
 *                  Default: NGNET_DEFAULT_MASTER
 *   stun           STUN URLs, comma separated; default stun:stun.l.google.com:19302
 *   turn           TURN URLs ("turn:host:3478", "turns:..."), comma separated
 *   turn_username, turn_credential   for every TURN entry
 *   name, map, mode      what the list shows
 *   protocol       the row's game_version, a short string ("0.75", "1.0", ...)
 *   max_players    the row's players_max
 *   country        two letter code (the master finds it by address when absent)
 *   key_file       the Ed25519 identity file; empty (default): in memory, new at every start
 *   cert_file      the DTLS certificate file; empty (default): in memory, new at every start
 *   port           the game's UDP port, when it is not known from an ENet host
 *   join_code      a join code for friends to play without a forwarded port: the match's room on public
 *                  Nostr relays (Atyha). Eight symbols of ABCDEFHJKMNPRTUVWXYZ34579 ("HK4M-7TRW"; pasted forms
 *                  are fine, p2p_code_norm); p2p_code_generate makes one. Needs WebRTC. Never sent to a master
 *   join_password  the room's password (CPace: the relays learn nothing of it); "" (default) none
 *   room_app       Atyha's application id of the room; default NGNET_ROOM_APP ("ngspades")
 *   relays         the room's relays, wss:// URLs separated by spaces; default Atyha's own list
 *   unlisted       "1": never announced to a master (a private match: friends join by its code only)
 *   bind           local address for the browsers' ICE (default any); for multi-homed hosts and tests
 * Returns 0 when set, -1 for an unknown key. Call before the server starts
 * (name, map, mode, protocol, max_players, country also work at any time). */
#define NGNET_DEFAULT_MASTER "https://master.shootanddestroy.obex.pw"
/* the room's default Atyha application id: a room of another game never answers ours */
#define NGNET_ROOM_APP "ngspades"
int ngnet_set(const char* key, const char* value);
/* the value now in force (environment included); NULL when unknown or unset.
   "master" gives the list separated by spaces */
const char* ngnet_get(const char* key);

/* what the program tells the library at runtime: any NULL keeps the value,
   a negative count keeps it. `info_json`, when not NULL, is the HELLOINFO
   answer (a JSON object text with "kind":"info"); NULL makes the library
   build a small one from these fields. */
typedef struct ngnet_info
{
    const char* name;
    const char* map;
    const char* mode;
    const char* protocol;
    int         players_current;
    int         players_max;
    const char* info_json;
} ngnet_info_t;
void ngnet_set_info(const ngnet_info_t* info);

/* ---- the server ---- */

typedef struct ngnet_server_events
{
    void* user;
    /* a WebRTC player asks to join: return 0 to take it; non zero and set *reason (shown to the player when it
       can be: "server full", "banned") to refuse. Optional. Called
       - for WebRTC direct (a browser that read this server's row) at its first STUN request, ip its address; a
         refusal is never shown (the request goes unanswered and the browser gives up);
       - for an offer from the room (a join code) with ip "" (no address yet): the reason goes back to the
         friend; called again with the address ICE found when it sends "connect" (bans), a refusal then closes
         it. */
    int (*offer)(void* user, const char* ip, const char** reason);
    /* a browser sent "connect <n>": the connection is open. To refuse it call conn_disconnect(conn, r, CONN_CLOSE_NOW) */
    void (*connect)(void* user, conn_t* conn, uint32_t connect_data);
    /* one game packet; channel 0 reliable, 1 unreliable */
    void (*receive)(void* user, conn_t* conn, uint8_t channel, const uint8_t* data, size_t len);
    /* the connection ended (the browser left, timed out or conn_disconnect(CONN_CLOSE) finished). Not sent after
       CONN_CLOSE_NOW. After it the conn is freed once in_use says no */
    void (*closed)(void* user, conn_t* conn);
    /* optional: non zero while the program still points at conn (a player kept for its grenades); the library
       frees the conn only when it says 0 */
    int (*in_use)(void* user, const conn_t* conn);
} ngnet_server_events_t;

/* Starts WebRTC (when the build has it and the configuration allows), the
   room (join_code) and the announce to the masters, for a game listening on UDP game_port. 0 on
   success (also when only the announce could start), -1 when off or failed.
   `events` is copied. */
int  ngnet_server_start(uint16_t game_port, const ngnet_server_events_t* events);
/* on the tick: every waiting event, the announce period, the room's relays and offers. Never blocks. */
void ngnet_service(void);
/* sends `leave`, closes the room, disconnects the browsers, stops WebRTC */
void ngnet_server_stop(void);
int  ngnet_server_running(void);
/* the ICE UDP port browsers use, 0 when WebRTC is not running */
uint16_t ngnet_webrtc_port(void);
/* open WebRTC connections whose conn.key is key, except one (a connection guard) */
int ngnet_server_count_from(uint32_t key, const conn_t* except);
/* open WebRTC connections now */
int ngnet_server_count(void);
/* the room's join code in canonical form ("HK4M7TRW"; join_code normalised), "" when none */
const char* ngnet_join_code(void);
/* the room (join_code with WebRTC): off (no code, no WebRTC, or it could not start), opening (no relay
   confirmed it yet) or open (friends can join; the log said "Room <CODE> open: friends join by its code
   <XXXX-XXXX>") */
typedef enum {
    NGNET_ROOM_OFF = 0,
    NGNET_ROOM_OPENING,
    NGNET_ROOM_OPEN,
} ngnet_room_state_t;
ngnet_room_state_t ngnet_room_state(void);
/* 1 once a master listed this server (over either family) */
int ngnet_master_listed(void);

/* ---- connect tokens (the master's POST /v1/token certificates) ----
   1 when the certificate is the master's token for THIS server's key and
   this nonce; else 0 and why ("format", "server", "expired", "nonce",
   "signature"). Optional: a game that does not use tokens never calls it. */
int ngnet_master_token_check(const uint8_t* nonce, size_t nonce_len, const uint8_t* cert, size_t cert_len,
                             const uint8_t* sig, size_t sig_len, const char** why);

/* 1 when a master announce answer gave the token key in the last `seconds` (a game stops asking for tokens when its
   master has been silent: a master that is down must not lock everyone out) */
int ngnet_master_token_trusted(unsigned seconds);

/* the 0.75 master's wire (what a classic server sends to a classic master): parse
   `u8 max_players, u16 port LE, name\0, mode\0, map\0`. 1 when it is one. */
int ngnet_classic_announce_parse(const uint8_t* data, size_t len, int* max_players, int* port, char* name,
                                 size_t name_size, char* mode, size_t mode_size, char* map, size_t map_size);

/* ---- for tests and tools ---- */

/* builds the signed envelope {"key","body","sig"} for a body (a JSON object text without "time", which is added)
   with the identity in key_file; malloc'd, NULL on failure */
char* ngnet_sign_body(const char* body_without_time);
/* the identity's public key, base64 (44 chars), loaded or made; "" on failure */
const char* ngnet_public_key(void);

#ifdef __cplusplus
}
#endif

#endif
