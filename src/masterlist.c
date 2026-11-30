/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "ngnet/masterlist.h"

int ngnet_list_url(const char* master, char* out, size_t size)
{
	if(!master || !*master)
		return 0;
	const char* host = strstr(master, "://");
	host = host ? host + 3 : master;
	const char* path = strchr(host, '/');
	size_t n = strlen(master);
	if(path && path[1] && strcmp(path, "/v1/servers") && strcmp(path, "/v1/servers/")) {
		snprintf(out, size, "%s", master); /* a list file of its own */
		return 1;
	}
	if(path && path[1])
		n = (size_t)(path - master); /* "/v1/servers" written out: the base is what we want */
	while(n > 0 && master[n - 1] == '/')
		n--;
	snprintf(out, size, "%.*s/serverlist.json", (int)n, master);
	return 1;
}

static void cp(char* dst, size_t size, const char* s)
{
	snprintf(dst, size, "%s", s ? s : "");
}

int ngnet_list_parse(const char* json, size_t length, const char* master, ngnet_list_cb cb, void* user)
{
	ngj_t* root = ngj_parse(json, length);
	if(!root || root->type != NGJ_ARR) {
		ngj_free(root);
		return -1;
	}
	int rows = 0;
	for(const ngj_t* e = root->child; e; e = e->next) {
		if(e->type != NGJ_OBJ)
			continue;
		const char* identifier = ngj_str(e, "identifier");
		if(!identifier || !*identifier)
			continue;
		ngnet_list_row_t r;
		memset(&r, 0, sizeof(r));
		cp(r.name, sizeof(r.name), ngj_str(e, "name"));
		cp(r.identifier, sizeof(r.identifier), identifier);
		cp(r.identifier6, sizeof(r.identifier6), ngj_str(e, "identifier6"));
		cp(r.map, sizeof(r.map), ngj_str(e, "map"));
		cp(r.game_mode, sizeof(r.game_mode), ngj_str(e, "game_mode"));
		cp(r.country, sizeof(r.country), ngj_str(e, "country"));
		cp(r.game_version, sizeof(r.game_version), ngj_str(e, "game_version"));
		cp(r.id, sizeof(r.id), ngj_str(e, "id"));
		cp(r.key, sizeof(r.key), ngj_str(e, "key"));
		cp(r.dtls_fingerprint, sizeof(r.dtls_fingerprint), ngj_str(e, "dtls_fingerprint"));
		cp(r.master, sizeof(r.master), master);
		r.latency = (int)ngj_num(e, "latency", 0);
		r.players_current = (int)ngj_num(e, "players_current", 0);
		r.players_max = (int)ngj_num(e, "players_max", 0);
		r.last_updated = (long)ngj_num(e, "last_updated", 0);
		r.webrtc = ngj_bool(e, "webrtc", 0);
		r.webrtc_port = (int)ngj_num(e, "webrtc_port", 0);
		if(r.webrtc_port < 0 || r.webrtc_port > 65535)
			r.webrtc_port = 0;
		char* info = NULL;
		char* ice = NULL;
		const ngj_t* v = ngj_get(e, "info");
		if(v && v->type == NGJ_OBJ) {
			info = strndup(v->raw, v->rawlen);
			r.info_json = info;
		}
		v = ngj_get(e, "ice_servers");
		if(v && v->type == NGJ_ARR && ngj_count(v) > 0) {
			ice = strndup(v->raw, v->rawlen);
			r.ice_json = ice;
		}
		rows++;
		if(cb)
			cb(&r, user);
		free(info);
		free(ice);
	}
	ngj_free(root);
	return rows;
}

#if !defined(__EMSCRIPTEN__) && !defined(NGNET_NO_HTTP)

int ngnet_list_fetch(const char* master, ngnet_list_cb cb, void* user)
{
	char url[400];
	if(!ngnet_list_url(master, url, sizeof(url)))
		return -1;
	char* body = NULL;
	long status = nghttp_sync("GET", url, NULL, 15, &body, NULL, 0, NULL);
	int rows = -1;
	if(status == 200 && body)
		rows = ngnet_list_parse(body, strlen(body), master, cb, user);
	free(body);
	return rows;
}

struct ngnet_list {
	int lane;
	size_t count, pending;
	int failed;
	char masters[16][256];
	uint32_t ids[16];
};

static int next_lane = 1000;

ngnet_list_t* ngnet_list_start(const char* const* masters, size_t count)
{
	ngnet_list_t* l = calloc(1, sizeof(*l));
	if(!l)
		return NULL;
	l->lane = next_lane++;
	for(size_t k = 0; k < count && l->count < 16; k++) {
		char url[400];
		if(!ngnet_list_url(masters[k], url, sizeof(url)))
			continue;
		nghttp_req_t req = {l->lane, "GET", url, NULL, 15, 0, 0, (int)l->count};
		uint32_t id = nghttp_submit(&req);
		cp(l->masters[l->count], sizeof(l->masters[0]), masters[k]);
		l->ids[l->count] = id;
		if(id == 0)
			l->failed++;
		else
			l->pending++;
		l->count++;
	}
	return l;
}

int ngnet_list_poll(ngnet_list_t* l, ngnet_list_cb cb, void* user)
{
	nghttp_result_t r;
	while(l->pending > 0 && nghttp_take(l->lane, &r)) {
		l->pending--;
		int rows = -1;
		if(r.status == 200 && r.body && r.tag >= 0 && (size_t)r.tag < l->count)
			rows = ngnet_list_parse(r.body, strlen(r.body), l->masters[r.tag], cb, user);
		if(rows < 0)
			l->failed++;
		free(r.body);
	}
	return l->pending == 0;
}

int ngnet_list_failed(const ngnet_list_t* l) { return l->failed; }
void ngnet_list_free(ngnet_list_t* l) { free(l); }

#endif
