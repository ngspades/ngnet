/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The browser's transport: the browser's RTCPeerConnection, driven by
   web/ngnet_web.js (an Emscripten --js-library). Two DataChannels, "reliable"
   (channel 0) and "unreliable" (channel 1, unordered, no retransmits); a text
   message is control ("connect <n>" from us once both are open, "disconnect
   <reason>" from the server), a binary one is one game packet. A friend's room
   is joined through Atyha (the page's global `Atyha`, web/atyha.global.js:
   public Nostr relays carry the offer and the answer), a listed server by
   WebRTC direct (its answer built from the row: no signalling at all).
   JavaScript only queues what arrives; tc_web_service drains it from the main
   loop. */

#ifdef __EMSCRIPTEN__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ngnet/host.h"
#include "ngnet/ngnet.h"
#include "ngnet/p2p.h"
#include "ngnet/transport.h"

#define WEB_STUN_DEFAULT "stun:stun.l.google.com:19302"

/* a room through Atyha; relays: wss URLs separated by spaces ("" Atyha's own); ice: the fallback when the host sends
   none, a JSON array of RTCIceServer objects (starts with '[') or STUN URLs separated by commas */
extern void ngnet_rtc_join_code(const char* code, const char* password, const char* app, const char* relays,
                                const char* ice, uint32_t connect_data);
/* WebRTC direct: no offer goes anywhere, the server's answer is built from its row */
extern void ngnet_rtc_direct(const char* address, int webrtc_port, const char* fingerprint, uint32_t connect_data);
extern int ngnet_rtc_peek(int* info);
extern void ngnet_rtc_pop(void* into);
extern int ngnet_rtc_send(int channel, const void* data, int length);
extern void ngnet_rtc_close(void);
extern int ngnet_rtc_rtt(void);
extern int ngnet_rtc_error(char* text, int size);

static int active, open;
static int channels_asked;
static ngnet_error_code_t error_code;
static char error_detail[160];

static void tc_web_reset(void)
{
	if(active)
		ngnet_rtc_close();
	active = open = 0;
}

static int tc_web_connect(const char* host, int port, int channels, uint32_t connect_data)
{
	(void)host, (void)port, (void)channels, (void)connect_data;
	error_code = NGNET_ERR_BAD_ENDPOINT; /* a browser joins by WebRTC only: transport_connect_endpoint */
	return -1;
}

static int tc_web_connect_endpoint(const ngnet_endpoint_t* ep, int channels, uint32_t connect_data)
{
	tc_web_reset();
	error_code = NGNET_ERR_NONE;
	*error_detail = 0;
	if(ep && ep->join_code && *ep->join_code) {
		char code[16];
		if(!p2p_code_norm(ep->join_code, code, sizeof(code))) {
			error_code = NGNET_ERR_BAD_CODE;
			return -1;
		}
		ngnet_rtc_join_code(code, ep->password ? ep->password : "", ep->app && *ep->app ? ep->app : NGNET_ROOM_APP,
		                    ep->relays ? ep->relays : "",
		                    ep->ice_json ? ep->ice_json : ep->stun && *ep->stun ? ep->stun : WEB_STUN_DEFAULT,
		                    connect_data);
	} else if(ep && ep->address && *ep->address && ep->webrtc_port > 0 && ep->webrtc_port <= 65535 &&
	          ep->fingerprint && *ep->fingerprint) {
		/* the address without IPv6's brackets: it goes into an SDP */
		char address[96];
		size_t length = strlen(ep->address);
		if(length >= 2 && ep->address[0] == '[' && ep->address[length - 1] == ']')
			snprintf(address, sizeof(address), "%.*s", (int)(length - 2), ep->address + 1);
		else
			snprintf(address, sizeof(address), "%s", ep->address);
		ngnet_rtc_direct(address, ep->webrtc_port, ep->fingerprint, connect_data);
	} else {
		error_code = NGNET_ERR_BAD_ENDPOINT;
		return -1;
	}
	channels_asked = channels < 1 ? 1 : channels > 2 ? 2 : channels;
	active = 1;
	open = 0;
	return 1;
}

static void error_set(void)
{
	char text[128];
	int status = ngnet_rtc_error(text, sizeof(text));
	error_detail[0] = 0;
	/* ngnet_web.js's statuses: Atyha's join errors as HTTP-like numbers */
	switch(status) {
		case 0: error_code = NGNET_ERR_NO_ANSWER; break;
		case -2: error_code = NGNET_ERR_NO_WEBRTC; break;
		case -3: error_code = NGNET_ERR_NO_RELAY; break;
		case 400: error_code = NGNET_ERR_BAD_CODE; break;
		case 401: error_code = NGNET_ERR_WRONG_PASSWORD; break;
		case 404: error_code = NGNET_ERR_CODE_NOT_FOUND; break;
		case 504: error_code = NGNET_ERR_NO_ANSWER; break;
		case 503:
			error_code = NGNET_ERR_SERVER_REFUSED;
			snprintf(error_detail, sizeof(error_detail), "%s", text);
			break;
		default: error_code = NGNET_ERR_NO_ANSWER; break;
	}
	ngnet_event("net", "action=webrtc_closed status=%d", status);
}

static int tc_web_service(struct transport_event* event, int timeout_ms)
{
	(void)timeout_ms; /* the browser runs its callbacks between frames */
	memset(event, 0, sizeof(*event));
	if(!active)
		return 0;
	int info[3]; /* type, length, reason */
	if(!ngnet_rtc_peek(info))
		return 0;
	event->type = info[0];
	switch(info[0]) {
		case TRANSPORT_EVENT_RECEIVE: {
			uint8_t* data = malloc(info[1] > 0 ? info[1] : 1);
			if(!data) {
				ngnet_rtc_pop(NULL);
				event->type = TRANSPORT_EVENT_NONE;
				break;
			}
			ngnet_rtc_pop(data);
			event->data = data;
			event->length = info[1];
			event->owned = data;
			break;
		}
		case TRANSPORT_EVENT_CONNECT:
			ngnet_rtc_pop(NULL);
			open = 1;
			break;
		case TRANSPORT_EVENT_DISCONNECT:
			ngnet_rtc_pop(NULL);
			event->reason = info[2];
			if(!open)
				error_set();
			ngnet_rtc_close();
			active = open = 0;
			break;
		default: ngnet_rtc_pop(NULL); event->type = TRANSPORT_EVENT_NONE;
	}
	return 1;
}

static void tc_web_event_done(struct transport_event* event)
{
	free(event->owned);
	event->owned = NULL;
}

static void tc_web_send(int channel, const void* data, size_t length, int reliable)
{
	(void)reliable; /* the channel decides */
	if(open)
		ngnet_rtc_send(channel, data, (int)length);
}

static int tc_web_channels(void) { return open ? channels_asked : 0; }
static unsigned tc_web_rtt(void) { return open ? (unsigned)ngnet_rtc_rtt() : 0; }
static int tc_web_active(void) { return active; }
static void tc_web_disconnect(uint32_t reason) { (void)reason; tc_web_reset(); }
static ngnet_error_code_t tc_web_error_code(void) { return error_code; }
static const char* tc_web_error_detail(void) { return error_detail; }

const struct transport_impl transport_web_rtc_impl = {
	.init = NULL,
	.connect = tc_web_connect,
	.connect_endpoint = tc_web_connect_endpoint,
	.service = tc_web_service,
	.event_done = tc_web_event_done,
	.send = tc_web_send,
	.channels = tc_web_channels,
	.rtt = tc_web_rtt,
	.active = tc_web_active,
	.disconnect = tc_web_disconnect,
	.disconnect_now = tc_web_disconnect,
	.reset = tc_web_reset,
	.error_code = tc_web_error_code,
	.error_detail = tc_web_error_detail,
};

#endif
