/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* Drives the selected transport implementation (include/ngnet/transport.h). */
#include <stdio.h>
#include <string.h>

#include "ngnet/transport.h"

static const char* (*tr_hook)(const char*);

void ngnet_set_tr(const char* (*tr)(const char*))
{
    tr_hook = tr;
}

static const char* tr(const char* s)
{
    if (tr_hook != NULL) {
        const char* t = tr_hook(s);
        return t != NULL ? t : s;
    }
    return s;
}

const char* ngnet_error_string(ngnet_error_code_t code)
{
    const char* e;
    switch (code) {
        case NGNET_ERR_NONE: return "";
        case NGNET_ERR_MASTER_UNREACHED: e = "The master server could not be reached"; break;
        case NGNET_ERR_MASTER_REFUSED: e = "The master server refused the connection"; break;
        case NGNET_ERR_NO_WEBRTC: e = "This device cannot open a WebRTC connection"; break;
        case NGNET_ERR_BAD_CODE: e = "That is not a join code"; break;
        case NGNET_ERR_CODE_NOT_FOUND: e = "Nobody is playing under that code"; break;
        case NGNET_ERR_NOT_LISTED: e = "The server is not listed any more"; break;
        case NGNET_ERR_NO_BROWSERS: e = "The server takes no WebRTC players"; break;
        case NGNET_ERR_RATE: e = "Too many tries: wait a minute"; break;
        case NGNET_ERR_SERVER_REFUSED: e = "The server refused the connection"; break;
        case NGNET_ERR_NO_ANSWER: e = "The server did not answer"; break;
        case NGNET_ERR_BAD_ENDPOINT: e = "No join code or server given"; break;
        case NGNET_ERR_RESOLVE: e = "The address could not be resolved"; break;
        case NGNET_ERR_WRONG_PASSWORD: e = "Wrong password"; break;
        case NGNET_ERR_NO_RELAY: e = "No relay could be reached: check the connection"; break;
        default: e = "Connection failed"; break;
    }
    return tr(e);
}

#ifdef __EMSCRIPTEN__
static const struct transport_impl* driver = &transport_web_rtc_impl;
#else
static const struct transport_impl* driver = &transport_enet_impl;
#endif
static const char* custom_name;
static void (*observer)(const struct transport_event*, void*);
static void* observer_user;

int transport_has_webrtc(void)
{
#if defined(__EMSCRIPTEN__) || defined(NGNET_CLIENT_WEBRTC)
    return 1;
#else
    return 0;
#endif
}

static void transport_switch(const struct transport_impl* impl, const char* name)
{
    if (driver != impl && driver->active()) {
        driver->reset(); /* the old one's connection must not stay open behind the new one */
    }
    driver      = impl;
    custom_name = name;
}

void transport_use_impl(const struct transport_impl* impl, const char* name)
{
    transport_switch(impl, name != NULL ? name : "custom");
}

void transport_use_address(void)
{
#ifdef __EMSCRIPTEN__
    transport_switch(&transport_web_rtc_impl, NULL);
#else
    transport_switch(&transport_enet_impl, NULL);
#endif
}

int transport_use_webrtc(void)
{
#if defined(__EMSCRIPTEN__)
    transport_switch(&transport_web_rtc_impl, NULL);
    return 1;
#elif defined(NGNET_CLIENT_WEBRTC)
    transport_switch(&transport_rtc_native_impl, NULL);
    return 1;
#else
    return 0;
#endif
}

const char* transport_name(void)
{
    if (custom_name != NULL) {
        return custom_name;
    }
#ifdef __EMSCRIPTEN__
    return "web";
#else
#ifdef NGNET_CLIENT_WEBRTC
    if (driver == &transport_rtc_native_impl) {
        return "webrtc";
    }
#endif
    return "enet";
#endif
}

void transport_init(void)
{
#ifndef __EMSCRIPTEN__
    if (transport_enet_impl.init != NULL) {
        transport_enet_impl.init();
    }
#endif
}

int transport_connect(const char* host, int port, int channels, uint32_t connect_data)
{
    return driver->connect(host, port, channels, connect_data);
}

int transport_connect_endpoint(const ngnet_endpoint_t* endpoint, int channels, uint32_t connect_data)
{
    if (endpoint == NULL || !transport_use_webrtc() || driver->connect_endpoint == NULL) {
        return -1;
    }
    return driver->connect_endpoint(endpoint, channels, connect_data);
}

void transport_set_observer(void (*fn)(const struct transport_event*, void*), void* user)
{
    observer      = fn;
    observer_user = user;
}

int transport_service(struct transport_event* event, int timeout_ms)
{
    int r = driver->service(event, timeout_ms);
    if (r > 0 && observer != NULL) {
        observer(event, observer_user);
    }
    return r;
}

void transport_event_done(struct transport_event* event) { driver->event_done(event); }
void transport_send(int channel, const void* data, size_t length, int reliable) { driver->send(channel, data, length, reliable); }
int transport_channels(void) { return driver->channels(); }
unsigned int transport_rtt(void) { return driver->rtt(); }
int transport_active(void) { return driver->active(); }
void transport_disconnect(uint32_t reason) { driver->disconnect(reason); }
void transport_disconnect_now(uint32_t reason) { driver->disconnect_now(reason); }
void transport_reset(void) { driver->reset(); }

ngnet_error_code_t transport_error_code(void)
{
    return driver->error_code();
}

const char* transport_error(void)
{
    ngnet_error_code_t c = driver->error_code();
    if (c == NGNET_ERR_SERVER_REFUSED && driver->error_detail != NULL && *driver->error_detail()) {
        return driver->error_detail(); /* the server's own words ("server full"), never translated here */
    }
    return ngnet_error_string(c);
}

float transport_connect_wait(void)
{
#ifdef NGNET_CLIENT_WEBRTC
    if (driver == &transport_rtc_native_impl) {
        return 45.0F; /* a room: up to 25 s to find the host, then the answer, ICE and DTLS */
    }
#endif
    return 2.5F;
}

/* "turn:user:pass@host" for the C API of libdatachannel, from the row's JSON */
#include "internal.h"
#include <stdlib.h>

int ngnet_ice_urls_from_json(const char* json, char** out, int max)
{
    int n = 0;
    if (json == NULL) {
        return 0;
    }
    ngj_t* j = ngj_parse(json, strlen(json));
    for (size_t k = 0; k < ngj_count(j) && n < max; k++) {
        const ngj_t* e = ngj_at(j, k);
        const char* urls = ngj_str(e, "urls");
        if (urls == NULL || !*urls) {
            const ngj_t* a = ngj_get(e, "urls");
            const ngj_t* f = ngj_at(a, 0);
            urls           = f != NULL && f->type == NGJ_STR ? f->str : NULL;
        }
        if (urls == NULL || !*urls) {
            continue;
        }
        const char* user  = ngj_str(e, "username");
        const char* cred  = ngj_str(e, "credential");
        const char* colon = strchr(urls, ':');
        char        combined[600];
        if (user && cred && colon && *user && *cred && !strchr(user, ':') && !strchr(user, '@') && !strchr(urls, '@')) {
            snprintf(combined, sizeof combined, "%.*s:%s:%s@%s", (int) (colon - urls), urls, user, cred, colon + 1);
        } else {
            snprintf(combined, sizeof combined, "%s", urls);
        }
        out[n] = strdup(combined);
        if (out[n] == NULL) {
            break;
        }
        n++;
    }
    ngj_free(j);
    return n;
}
