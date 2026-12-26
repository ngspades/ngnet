/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The desktop's WebRTC transport (libdatachannel's C API), generalised from the
   game client's transport_rtc.c: a friend's room by its join code. The contract
   with the server is the browser's: two DataChannels, "reliable" (channel 0)
   and "unreliable" (ordered: false, maxRetransmits: 0, channel 1), made before
   the offer; no trickle ICE (the offer goes once gathering is complete); text
   is control ("connect <n>" from us first, "disconnect <reason>" from the
   server) and binary is one game packet. The signalling goes through Atyha
   (deps/atyha): public Nostr relays carry the offer and the answer to the room
   of that code, the code and the room's password authenticate both sides
   (CPace), and the host's ICE servers come with its reply; no server of ours
   sees the join. The relays' WebSocket is libdatachannel's own. The peer
   connection and its signalling run on a thread of their own (Atyha is
   polled there) and only queue; the program drains the queue from
   transport_service.

   WebRTC direct (a listed server's address, webrtc_port, fingerprint) is the
   browser's only: it needs our offer's ICE username and password set to one
   string, which libdatachannel's C API cannot do (its C++ LocalDescriptionInit
   can); a native build answers NGNET_ERR_BAD_ENDPOINT. */

#ifdef NGNET_CLIENT_WEBRTC

#include <rtc/rtc.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <atyha.h>

#include "internal.h"
#include "ngnet/p2p.h"
#include "ngnet/transport.h"

#define RTC_STUN_DEFAULT "stun:stun.l.google.com:19302"
#define RTC_MAX_ICE      8

static struct {
	int pc;
	int dc[2];
	int opens;
	volatile int stop;
	volatile int ended;
	uint32_t connect_data;
	char code[16];
	char password[256];
	char app[72];
	char relays[1024];
	char ice_json[2048];
	char stun[512];
	char bind[64];
} conn;

static struct transport_event* queue;
static size_t queue_n, queue_cap;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static pthread_t thread;
static int thread_running;
/* a generation per connection: callbacks and the worker carry the one they were made for, and the queue takes nothing
   from an older one (libdatachannel calls RTC_CLOSED late, on its own thread) */
static unsigned gen;
static ngnet_error_code_t error_code;
static char error_detail[160];

static void rtc_log(rtcLogLevel level, const char* message)
{
	(void)level;
	if(message && *message)
		ngnet_error("%s", message);
}

static uint64_t now_ms(void) { return ngnet_now_ns() / 1000000ULL; }
static unsigned gen_of(void* p) { return (unsigned)(uintptr_t)p; }

static void queue_clear_locked(void)
{
	for(size_t k = 0; k < queue_n; k++)
		free(queue[k].owned);
	queue_n = 0;
}

static void queue_push(unsigned g, int type, const void* data, size_t length, uint32_t reason)
{
	pthread_mutex_lock(&mu);
	if(g != gen || (type == TRANSPORT_EVENT_DISCONNECT && conn.ended)) {
		pthread_mutex_unlock(&mu);
		return;
	}
	if(queue_n == queue_cap) {
		size_t cap = queue_cap < 16 ? 16 : queue_cap * 2;
		struct transport_event* bigger = realloc(queue, cap * sizeof(*bigger));
		if(!bigger) {
			pthread_mutex_unlock(&mu);
			return;
		}
		queue = bigger;
		queue_cap = cap;
	}
	struct transport_event* e = queue + queue_n++;
	memset(e, 0, sizeof(*e));
	e->type = type;
	e->reason = reason;
	if(type == TRANSPORT_EVENT_DISCONNECT)
		conn.ended = 1;
	if(data != NULL) {
		uint8_t* copy = malloc(length > 0 ? length : 1);
		if(copy) {
			if(length > 0)
				memcpy(copy, data, length);
			e->data = copy;
			e->length = length;
			e->owned = copy;
		}
	}
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}

static void set_error(ngnet_error_code_t code, const char* detail)
{
	pthread_mutex_lock(&mu);
	error_code = code;
	snprintf(error_detail, sizeof(error_detail), "%s", detail ? detail : "");
	pthread_mutex_unlock(&mu);
}

static void end(unsigned g, uint32_t reason) { queue_push(g, TRANSPORT_EVENT_DISCONNECT, NULL, 0, reason); }

static void on_state(int id, rtcState state, void* ptr)
{
	(void)id;
	if(state == RTC_NEW || state == RTC_CONNECTING || state == RTC_CONNECTED)
		return;
	end(gen_of(ptr), 0);
}

static void on_open(int id, void* ptr)
{
	(void)id;
	pthread_mutex_lock(&mu);
	if(gen_of(ptr) == gen && conn.opens < 2)
		conn.opens++;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}

static void on_message(int id, const char* buffer, int size, void* ptr)
{
	(void)id;
	if(conn.opens < 2 || buffer == NULL)
		return;
	unsigned g = gen_of(ptr);
	if(size < 0) { /* a string: the control line */
		static const char verb[] = "disconnect ";
		if(!strncmp(buffer, verb, sizeof(verb) - 1) && buffer[sizeof(verb) - 1] >= '0' && buffer[sizeof(verb) - 1] <= '9')
			end(g, (uint32_t)strtoul(buffer + sizeof(verb) - 1, NULL, 10));
		else
			ngnet_warn("webrtc: control message ignored: %.64s", buffer); /* a newer server's line is no reason to hang up */
	} else {
		queue_push(g, TRANSPORT_EVENT_RECEIVE, buffer, (size_t)size, 0);
	}
}

/* the local description once every candidate is in it (no trickle): it says so itself. This machine's own addresses
   are in it at once, the public one only when a STUN server has answered, and behind a NAT the host needs that one.
   When the wait is over (a STUN or TURN server that does not answer) what is there has to do */
static const char* sdp_read(int pc, uint64_t wait)
{
	static char sdp[16384];
	uint64_t until = now_ms() + wait;
	while(!conn.stop) {
		int late = now_ms() >= until;
		if(rtcGetLocalDescription(pc, sdp, sizeof(sdp)) > 0 && strstr(sdp, "\na=candidate") &&
		   (late || strstr(sdp, "\na=end-of-candidates")))
			return sdp;
		if(late)
			break;
		ngnet_sleep_ms(50);
	}
	return NULL;
}

/* the room's next event of the kind wanted (ATYHA_EV_NEED_OFFER, then ATYHA_EV_ANSWER): 0 when it came, -1 when the
   join failed (the error set) or the program gave up. Atyha keeps its own deadlines (spec 7.1): this only pumps it */
static int room_wait(atyha_joiner* joiner, atyha_event_type want, atyha_event* ev)
{
	for(;;) {
		if(conn.stop) {
			atyha_joiner_cancel(joiner);
			return -1;
		}
		while(atyha_joiner_poll(joiner, atyha_now_ms(), ev)) {
			if(ev->type == want)
				return 0;
			if(ev->type == ATYHA_EV_LOG) {
				ngnet_event("net", "action=room_log text=\"%s\"", ev->text ? ev->text : "");
				continue;
			}
			if(ev->type != ATYHA_EV_ERROR)
				continue;
			switch(ev->error) {
				case ATYHA_ERR_BAD_CODE: set_error(NGNET_ERR_BAD_CODE, ""); break;
				case ATYHA_ERR_NO_RELAY: set_error(NGNET_ERR_NO_RELAY, ""); break;
				case ATYHA_ERR_NO_ROOM: set_error(NGNET_ERR_CODE_NOT_FOUND, ""); break;
				case ATYHA_ERR_WRONG_PASSWORD: set_error(NGNET_ERR_WRONG_PASSWORD, ""); break;
				case ATYHA_ERR_REJECTED: set_error(NGNET_ERR_SERVER_REFUSED, ev->reason); break;
				case ATYHA_ERR_CANCELLED: break;
				default: set_error(NGNET_ERR_NO_ANSWER, ""); break;
			}
			ngnet_event("net", "action=room_failed code=%s error=%s", conn.code, atyha_error_name(ev->error));
			return -1;
		}
		ngnet_sleep_ms(20);
	}
}

static void room_free(atyha_joiner* joiner, atyha_ws_backend* ws)
{
	if(joiner != NULL)
		atyha_joiner_destroy(joiner);
	ngnet_atyha_transport_free(ws);
}

/* the ICE servers: the host's (from its reply), else the endpoint's ice_json, else its STUN list */
static int ice_list(const atyha_event* ev, char** ice)
{
	int n_ice = 0;
	for(int k = 0; ev->ice != NULL && k < ev->ice_count; k++) {
		for(int u = 0; u < ev->ice[k].url_count && n_ice < RTC_MAX_ICE; u++) {
			char url[600];
			if(atyha_ice_url_libdatachannel(&ev->ice[k], u, url, sizeof(url)) >= sizeof(url))
				continue;
			ice[n_ice] = strdup(url);
			if(ice[n_ice])
				n_ice++;
		}
	}
	if(n_ice == 0 && conn.ice_json[0])
		n_ice = ngnet_ice_urls_from_json(conn.ice_json, ice, RTC_MAX_ICE);
	if(n_ice == 0) {
		char copy[512];
		snprintf(copy, sizeof(copy), "%s", conn.stun[0] ? conn.stun : RTC_STUN_DEFAULT);
		for(char* p = copy; p && *p && n_ice < RTC_MAX_ICE;) {
			char* comma = strchr(p, ',');
			if(comma)
				*comma = 0;
			ice[n_ice] = strdup(p);
			if(ice[n_ice])
				n_ice++;
			p = comma ? comma + 1 : NULL;
		}
	}
	return n_ice;
}

static void* worker(void* arg)
{
	unsigned g = gen_of(arg);
	int pc = -1;
	const char* why = "closed";
	atyha_ws_backend* ws = NULL;
	atyha_joiner* joiner = NULL;
	ngnet_atyha_relays_t relays;
	ngnet_info("webrtc: worker %u start code=%s", g, conn.code);

	/* 1. the room: Atyha finds the host through public relays, checks the code and the password (CPace) and hands
	   over the host's ICE servers. No server of ours is asked anything */
	atyha_join_config jc;
	memset(&jc, 0, sizeof(jc));
	jc.app = conn.app;
	jc.code = conn.code;
	jc.password = conn.password;
	jc.timeout_ms = ngnet_atyha_timeout();
	if(ngnet_atyha_transport(&jc.transport, &ws, conn.relays, &relays))
		joiner = atyha_joiner_create(&jc);
	if(joiner == NULL) {
		set_error(NGNET_ERR_NO_WEBRTC, "");
		end(g, 0);
		why = "no_joiner";
		goto out;
	}
	atyha_event ev;
	if(room_wait(joiner, ATYHA_EV_NEED_OFFER, &ev) < 0) {
		end(g, 0);
		why = "room";
		goto out;
	}
	ngnet_event("net", "action=room_found code=%s ice=%d", conn.code, ev.ice_count);

	/* 2. the peer connection, the channels inside it */
	char* ice[RTC_MAX_ICE];
	int n_ice = ice_list(&ev, ice);
	rtcInitLogger(getenv("NGNET_RTC_LOG") ? RTC_LOG_DEBUG : RTC_LOG_ERROR, rtc_log);
	rtcConfiguration config;
	memset(&config, 0, sizeof(config));
	config.iceServers = (const char**)ice;
	config.iceServersCount = n_ice;
	config.bindAddress = conn.bind[0] ? conn.bind : NULL;
	pc = rtcCreatePeerConnection(&config);
	for(int k = 0; k < n_ice; k++)
		free(ice[k]);
	if(pc < 0) {
		set_error(NGNET_ERR_NO_WEBRTC, "");
		end(g, 0);
		why = "no_peer";
		goto out;
	}
	pthread_mutex_lock(&mu);
	conn.pc = pc;
	pthread_mutex_unlock(&mu);
	rtcSetUserPointer(pc, (void*)(uintptr_t)g);
	rtcSetStateChangeCallback(pc, on_state);
	conn.dc[0] = rtcCreateDataChannel(pc, "reliable");
	rtcDataChannelInit init;
	memset(&init, 0, sizeof(init));
	init.reliability.unordered = 1;
	init.reliability.unreliable = 1;
	init.reliability.maxRetransmits = 0;
	conn.dc[1] = rtcCreateDataChannelEx(pc, "unreliable", &init);
	if(conn.dc[0] < 0 || conn.dc[1] < 0) {
		set_error(NGNET_ERR_NO_WEBRTC, "");
		end(g, 0);
		why = "no_channel";
		goto out;
	}
	for(int k = 0; k < 2; k++) {
		rtcSetUserPointer(conn.dc[k], (void*)(uintptr_t)g);
		rtcSetOpenCallback(conn.dc[k], on_open);
		rtcSetMessageCallback(conn.dc[k], on_message);
	}

	/* 3. the offer, every candidate in it, through the room; the host's answer set */
	const char* sdp_local = sdp_read(pc, 5000);
	int ok = 0;
	if(sdp_local && atyha_joiner_set_offer(joiner, sdp_local) == 0 && room_wait(joiner, ATYHA_EV_ANSWER, &ev) == 0)
		ok = rtcSetRemoteDescription(pc, ev.sdp, "answer") == RTC_ERR_SUCCESS;
	/* the signalling is over either way: the relays are let go */
	room_free(joiner, ws);
	joiner = NULL;
	ws = NULL;
	if(!ok) {
		if(error_code == NGNET_ERR_NONE && !conn.stop)
			set_error(NGNET_ERR_NO_ANSWER, "");
		end(g, 0);
		why = "offer";
		goto out;
	}

	/* 4. both channels open, then our "connect" in text, first of all: the server accepts nothing before it */
	uint64_t until = now_ms() + 10000;
	while(conn.opens < 2 && now_ms() < until) {
		if(conn.stop) {
			why = "stopped";
			goto out;
		}
		ngnet_sleep_ms(50);
	}
	if(conn.opens == 2) {
		char control[32];
		snprintf(control, sizeof(control), "connect %u", (unsigned)conn.connect_data);
		if(rtcSendMessage(conn.dc[0], control, -1) >= 0) {
			ngnet_event("net", "action=connect transport=webrtc");
			queue_push(g, TRANSPORT_EVENT_CONNECT, NULL, 0, 0);
		} else {
			set_error(NGNET_ERR_NO_ANSWER, "");
			end(g, 0);
		}
	} else {
		set_error(NGNET_ERR_NO_ANSWER, "");
		end(g, 0);
	}
	/* 5. the rest is the callbacks'; this thread goes home when the program asks or the server left */
	while(!conn.stop && !conn.ended) /* ended: the connection's one DISCONNECT is queued */
		ngnet_sleep_ms(50);
	why = conn.stop ? "stopped" : "closed";
out:
	room_free(joiner, ws);
	if(pc >= 0)
		rtcDeletePeerConnection(pc);
	pthread_mutex_lock(&mu);
	if(conn.pc == pc)
		conn.pc = 0;
	thread_running = 0;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	ngnet_info("webrtc: worker %u end why=%s", g, why);
	return NULL;
}

static int tc_rtc_connect_endpoint(const ngnet_endpoint_t* ep, int channels, uint32_t connect_data)
{
	(void)channels;
	if(ep == NULL || !ep->join_code || !*ep->join_code) {
		/* WebRTC direct (address, webrtc_port, fingerprint) included: the C API cannot set our ICE credentials */
		set_error(NGNET_ERR_BAD_ENDPOINT, "");
		return -1;
	}
	transport_reset();
	set_error(NGNET_ERR_NONE, "");
	char code[16] = "";
	if(!p2p_code_norm(ep->join_code, code, sizeof(code))) {
		set_error(NGNET_ERR_BAD_CODE, "");
		return -1;
	}
	pthread_mutex_lock(&mu);
	if(thread_running) {
		pthread_mutex_unlock(&mu); /* the last connection is still going home: the caller retries */
		return 0;
	}
	gen++;
	unsigned g = gen;
	queue_clear_locked();
	conn.opens = 0;
	conn.stop = 0;
	conn.ended = 0;
	conn.pc = 0;
	conn.dc[0] = conn.dc[1] = 0;
	conn.connect_data = connect_data;
	snprintf(conn.code, sizeof(conn.code), "%s", code);
	snprintf(conn.password, sizeof(conn.password), "%s", ep->password ? ep->password : "");
	snprintf(conn.app, sizeof(conn.app), "%s", ep->app && *ep->app ? ep->app : NGNET_ROOM_APP);
	snprintf(conn.relays, sizeof(conn.relays), "%s", ep->relays ? ep->relays : "");
	snprintf(conn.ice_json, sizeof(conn.ice_json), "%s", ep->ice_json ? ep->ice_json : "");
	snprintf(conn.stun, sizeof(conn.stun), "%s", ep->stun ? ep->stun : "");
	snprintf(conn.bind, sizeof(conn.bind), "%s", ep->bind_address ? ep->bind_address : "");
	thread_running = 1;
	int failed = pthread_create(&thread, NULL, worker, (void*)(uintptr_t)g) != 0;
	if(failed)
		thread_running = 0;
	else
		pthread_detach(thread);
	pthread_mutex_unlock(&mu);
	return failed ? 0 : 1;
}

static int tc_rtc_connect(const char* host, int port, int channels, uint32_t connect_data)
{
	(void)host, (void)port, (void)channels, (void)connect_data;
	set_error(NGNET_ERR_BAD_ENDPOINT, "");
	return -1; /* a WebRTC join has no host and port: transport_connect_endpoint */
}

static struct timespec deadline(uint64_t ms)
{
	struct timespec at;
	clock_gettime(CLOCK_REALTIME, &at);
	at.tv_sec += (time_t)(ms / 1000);
	at.tv_nsec += (long)(ms % 1000) * 1000000L;
	if(at.tv_nsec >= 1000000000L) {
		at.tv_sec++;
		at.tv_nsec -= 1000000000L;
	}
	return at;
}

static int tc_rtc_service(struct transport_event* event, int timeout_ms)
{
	memset(event, 0, sizeof(*event));
	pthread_mutex_lock(&mu);
	uint64_t until = now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
	while(queue_n == 0 && now_ms() < until) {
		uint64_t now = now_ms();
		struct timespec wait = deadline(until > now ? until - now : 1);
		pthread_cond_timedwait(&cv, &mu, &wait);
	}
	if(queue_n == 0) {
		pthread_mutex_unlock(&mu);
		return 0;
	}
	*event = queue[0];
	memmove(queue, queue + 1, (queue_n - 1) * sizeof(*queue));
	queue_n--;
	pthread_mutex_unlock(&mu);
	return 1;
}

static void tc_rtc_event_done(struct transport_event* event)
{
	free(event->owned);
	event->owned = NULL;
}

static void tc_rtc_send(int channel, const void* data, size_t length, int reliable)
{
	(void)reliable; /* the channel decides */
	pthread_mutex_lock(&mu);
	int id = conn.opens == 2 && !conn.ended ? (channel < 2 ? conn.dc[channel] : conn.dc[0]) : 0;
	if(id != 0 && rtcIsOpen(id)) {
		/* the movement repeats whole in the next packet: one stuck behind a slow link is dropped */
		if(!(channel == 1 && rtcGetBufferedAmount(id) > 65536))
			rtcSendMessage(id, data, (int)length);
	}
	pthread_mutex_unlock(&mu);
}

static int tc_rtc_channels(void)
{
	pthread_mutex_lock(&mu);
	int c = conn.opens == 2 ? 2 : 0;
	pthread_mutex_unlock(&mu);
	return c;
}

static unsigned tc_rtc_rtt(void) { return 0; /* the C API has no rtt */ }

static int tc_rtc_active(void)
{
	pthread_mutex_lock(&mu);
	int a = thread_running != 0;
	pthread_mutex_unlock(&mu);
	return a;
}

static void say_goodbye(uint32_t reason)
{
	if(conn.opens == 2 && !conn.ended && conn.dc[0] > 0 && rtcIsOpen(conn.dc[0])) {
		char control[32];
		snprintf(control, sizeof(control), "disconnect %u", (unsigned)reason);
		rtcSendMessage(conn.dc[0], control, -1);
	}
}

static void tc_rtc_disconnect(uint32_t reason)
{
	pthread_mutex_lock(&mu);
	say_goodbye(reason);
	conn.stop = 1;
	int pc = conn.pc;
	pthread_mutex_unlock(&mu);
	if(pc > 0)
		rtcClosePeerConnection(pc); /* its end pushes our DISCONNECT back */
}

/* a new generation first, so the close's own callbacks queue nothing, then every queued event freed */
static void forget(void)
{
	pthread_mutex_lock(&mu);
	gen++;
	conn.stop = 1;
	queue_clear_locked();
	int pc = conn.pc;
	pthread_mutex_unlock(&mu);
	if(pc > 0)
		rtcClosePeerConnection(pc);
}

static void tc_rtc_disconnect_now(uint32_t reason)
{
	pthread_mutex_lock(&mu);
	say_goodbye(reason);
	pthread_mutex_unlock(&mu);
	forget();
}

static void tc_rtc_reset(void) { forget(); }
static ngnet_error_code_t tc_rtc_error_code(void) { return error_code; }
static const char* tc_rtc_error_detail(void) { return error_detail; }

const struct transport_impl transport_rtc_native_impl = {
	.init = NULL,
	.connect = tc_rtc_connect,
	.connect_endpoint = tc_rtc_connect_endpoint,
	.service = tc_rtc_service,
	.event_done = tc_rtc_event_done,
	.send = tc_rtc_send,
	.channels = tc_rtc_channels,
	.rtt = tc_rtc_rtt,
	.active = tc_rtc_active,
	.disconnect = tc_rtc_disconnect,
	.disconnect_now = tc_rtc_disconnect_now,
	.reset = tc_rtc_reset,
	.error_code = tc_rtc_error_code,
	.error_detail = tc_rtc_error_detail,
};

#endif
