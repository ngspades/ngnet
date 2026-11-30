/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_MASTERLIST_H
#define NGNET_MASTERLIST_H

/*
 * The server list reader: GET <master>/serverlist.json (the master's README: the
 * classic 0.75 list's ten columns first, then id, key, webrtc, identifier6,
 * webrtc_port, dtls_fingerprint, info, ice_servers, last_seen, source). The
 * program passes the master URLs; every row remembers which master listed it.
 * A browser joins a row by WebRTC direct: ngnet_endpoint_t's address (from the
 * identifier), webrtc_port and fingerprint (dtls_fingerprint); the master
 * carries no signalling. No game knowledge here: the
 * identifier is returned as the master wrote it ("aos10://1.2.3.4:32887",
 * "aos://16777343:32887"); reading it is the program's.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ngnet_list_row {
	char name[96];
	char identifier[96];
	char identifier6[96];
	char map[48];
	char game_mode[32];
	char country[8];
	char game_version[32];
	char id[40];               /* the row's id on the master; "" for a classic row */
	char key[64];
	char dtls_fingerprint[128]; /* "sha-256 AB:CD:..." (103 bytes): whole, WebRTC direct puts it in an SDP */
	char master[256];          /* the master (base URL as the program gave it) that listed this row */
	int latency;
	int players_current;
	int players_max;
	long last_updated;
	int webrtc;                /* 1 when the server takes WebRTC players */
	int webrtc_port;           /* the server's WebRTC (ICE UDP) port, 0 when the row has none */
	const char* info_json;     /* the row's HELLOINFO object as JSON text, NULL when none (valid until the callback returns) */
	const char* ice_json;      /* the row's ice_servers array as JSON text, NULL when none (valid until the callback returns) */
} ngnet_list_row_t;

typedef void (*ngnet_list_cb)(const ngnet_list_row_t* row, void* user);

/* "https://host" gives "https://host/serverlist.json"; a URL that already has a path (a classic list's
   "http://x/serverlist.json") is used as it is */
int ngnet_list_url(const char* master, char* out, size_t size);

/* parses one list's body and calls cb for each row; `master` is stored in the rows. Returns the rows, -1 when the body is
   not a list. Needs no network: a browser feeds it what its own fetch() got. */
int ngnet_list_parse(const char* json, size_t length, const char* master, ngnet_list_cb cb, void* user);

#if !defined(__EMSCRIPTEN__) && !defined(NGNET_NO_HTTP)
/* needs libcurl (not with NGNET_NO_HTTP: a program that fetches the lists itself, a phone or a console
   with no libcurl, and only calls ngnet_list_parse)
   blocking GET of one master's list (call from a thread of your own); rows or -1 */
int ngnet_list_fetch(const char* master, ngnet_list_cb cb, void* user);

/* the same for several masters at once, without blocking: libcurl runs on worker threads */
typedef struct ngnet_list ngnet_list_t;
ngnet_list_t* ngnet_list_start(const char* const* masters, size_t count);
/* call every frame: cb gets the rows of each master as its answer arrives; returns 1 when every master has answered
   (or failed), else 0 */
int ngnet_list_poll(ngnet_list_t* list, ngnet_list_cb cb, void* user);
/* masters that could not be read so far */
int ngnet_list_failed(const ngnet_list_t* list);
void ngnet_list_free(ngnet_list_t* list);
#endif

#ifdef __cplusplus
}
#endif

#endif
