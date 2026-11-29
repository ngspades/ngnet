/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
#ifndef NGNET_TRANSPORT_H
#define NGNET_TRANSPORT_H

/*
 * ngnet, the client side: the one connection to a game server, whatever
 * carries it. A build can carry more than one:
 *  - ENet (transport_enet.c) for a plain address, native builds;
 *  - WebRTC for a join through a master server: by a listed server's id or a
 *    join code. The desktop one (transport_rtc.c, libdatachannel) and the
 *    browser one (transport_web.c + web/ngnet_web.js, Emscripten).
 * The program only calls the transport_* functions and never knows which is
 * under them. Channel 0 is reliable and ordered, channel 1 unreliable; a
 * packet is the same bytes on every carrier. The connect data is opaque: the
 * server receives it as ENet's connect data (or the DataChannel's "connect <n>").
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* channels of a connection: 0 reliable and ordered, 1 unreliable */
#define NGNET_CHANNELS 2

enum {
	TRANSPORT_EVENT_NONE,
	TRANSPORT_EVENT_CONNECT,
	TRANSPORT_EVENT_RECEIVE,
	TRANSPORT_EVENT_DISCONNECT,
};

struct transport_event {
	int type;
	const uint8_t* data; /* RECEIVE: one packet, until transport_event_done */
	size_t length;
	uint32_t reason; /* DISCONNECT: what ENet carries as disconnect data */
	void* owned;
};

/* why a connection could not start or open: a code the program can translate,
   plus an English default text (ngnet_error_string; transport_error) */
typedef enum {
	NGNET_ERR_NONE = 0,
	NGNET_ERR_MASTER_UNREACHED,  /* the master server could not be reached */
	NGNET_ERR_MASTER_REFUSED,    /* the master server refused the connection */
	NGNET_ERR_NO_WEBRTC,         /* this device cannot open a WebRTC connection */
	NGNET_ERR_BAD_CODE,          /* that is not a join code */
	NGNET_ERR_CODE_NOT_FOUND,    /* nobody is playing under that code */
	NGNET_ERR_NOT_LISTED,        /* the server is not listed any more (404) */
	NGNET_ERR_NO_BROWSERS,       /* the server takes no WebRTC players (409) */
	NGNET_ERR_RATE,              /* too many tries: wait a minute (429) */
	NGNET_ERR_SERVER_REFUSED,    /* the server refused (503); transport_error() has its own reason when it gave one */
	NGNET_ERR_NO_ANSWER,         /* the server did not answer (504, or no answer in time) */
	NGNET_ERR_BAD_ENDPOINT,      /* no master or no server id / code */
	NGNET_ERR_RESOLVE,           /* the address could not be resolved */
} ngnet_error_code_t;

/* the English default of a code ("" for NGNET_ERR_NONE), passed through the tr hook when one is set */
const char* ngnet_error_string(ngnet_error_code_t code);
/* an optional translator: called with the English text, returns the text to show (may return the same) */
void ngnet_set_tr(const char* (*tr)(const char* english));

/* where a WebRTC join goes: a master server and either a server of its list or a join code. The library holds no
   allowlist and no protocol check: whatever the master serves can be joined */
typedef struct ngnet_endpoint {
	const char* master;    /* the master's base URL, "https://host", no trailing slash needed */
	const char* server_id; /* join a listed server by its row's "id", or */
	const char* join_code; /* by join code (pasted forms such as "abc-def" are fine) */
	const char* ice_json;  /* the row's "ice_servers" as JSON text; NULL: a join code asks the master, else STUN only */
	const char* stun;      /* comma separated STUN URLs when there is no ice_json (NULL: stun.l.google.com) */
	const char* bind_address; /* local address for ICE (desktop WebRTC only; NULL: any) */
} ngnet_endpoint_t;

void transport_init(void);
/* starts a connection (the previous one is reset first). -1 when the address
   cannot be used, 0 when no connection could be started, 1 when started: its
   CONNECT or DISCONNECT event follows */
int transport_connect(const char* host, int port, int channels, uint32_t connect_data);
/* the same through a master server's WebRTC signalling (selects the WebRTC
   transport first, as transport_use_webrtc does). -1 for a bad endpoint or a
   build without WebRTC */
int transport_connect_endpoint(const ngnet_endpoint_t* endpoint, int channels, uint32_t connect_data);
/* the next event, waiting up to timeout_ms for one natively (the web never
   waits). > 0 when *event was filled */
int transport_service(struct transport_event* event, int timeout_ms);
void transport_event_done(struct transport_event* event);
void transport_send(int channel, const void* data, size_t length, int reliable);
/* channels the server agreed to */
int transport_channels(void);
/* round trip time in ms, 0 when unknown */
unsigned int transport_rtt(void);
/* a connection exists (started, open or closing) */
int transport_active(void);
/* asks the server to end it; the DISCONNECT event says when it did */
void transport_disconnect(uint32_t reason);
/* tells the server and forgets the connection at once */
void transport_disconnect_now(uint32_t reason);
/* forgets the connection without telling the server */
void transport_reset(void);
/* why the last connection could not start or open: the code, and its text for the player
   (translated when a tr hook is set; "" when there was none) */
ngnet_error_code_t transport_error_code(void);
const char* transport_error(void);

/* ---- the implementations ---- */

struct transport_impl {
	void (*init)(void); /* may be NULL */
	int (*connect)(const char* host, int port, int channels, uint32_t connect_data);
	/* WebRTC ones: NULL for ENet */
	int (*connect_endpoint)(const ngnet_endpoint_t* endpoint, int channels, uint32_t connect_data);
	int (*service)(struct transport_event* event, int timeout_ms);
	void (*event_done)(struct transport_event* event);
	void (*send)(int channel, const void* data, size_t length, int reliable);
	int (*channels)(void);
	unsigned (*rtt)(void);
	int (*active)(void);
	void (*disconnect)(uint32_t reason);
	void (*disconnect_now)(uint32_t reason);
	void (*reset)(void);
	ngnet_error_code_t (*error_code)(void);
	/* the server's own words for NGNET_ERR_SERVER_REFUSED, "" otherwise */
	const char* (*error_detail)(void);
};

/* the plain address: ENet on a native build, the browser's WebRTC on the web */
void transport_use_address(void);
/* the WebRTC one; 0 when the build has none (the driver is left as it was) */
int transport_use_webrtc(void);
/* any other implementation (a recorded demo, a local loopback): the caller owns it */
void transport_use_impl(const struct transport_impl* impl, const char* name);
/* "enet", "webrtc" (desktop), "web" (browser) or the name given to transport_use_impl */
const char* transport_name(void);
/* does this build carry the WebRTC join at all */
int transport_has_webrtc(void);
/* how long a native connect should wait for its CONNECT event: WebRTC gathers every candidate and walks DTLS, seconds
   more than ENet's handshake */
float transport_connect_wait(void);
/* a call seen on every event from a real connection (a demo recorder): NULL none */
void transport_set_observer(void (*fn)(const struct transport_event* event, void* user), void* user);

/* native builds: the ENet peer as "ip:port", and whether it is a local address; 0 with no peer */
int transport_enet_peer(char* out, size_t size, int* local);

extern const struct transport_impl transport_enet_impl;
extern const struct transport_impl transport_rtc_native_impl; /* desktop WebRTC (NGNET_CLIENT_WEBRTC) */
extern const struct transport_impl transport_web_rtc_impl;    /* browser (Emscripten) */

/* the ICE servers of a row's "ice_servers" JSON for libdatachannel's C API: "turn:user:pass@host:3478" (malloc'd
   strings in out, at most max; the caller frees each). The browser takes the JSON as it is. */
int ngnet_ice_urls_from_json(const char* json, char** out, int max);

#ifdef __cplusplus
}
#endif

#endif
