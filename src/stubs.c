/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* What a build without NGNET_WEBRTC or NGNET_MASTER links instead. */
#include <string.h>

#include "internal.h"

#ifdef NGNET_NO_WEBRTC
static ngnet_server_events_t ev;
uint16_t ngnet_webrtc_port(void) { return 0; }
const char* ngnet_rtc_fingerprint(void) { return ""; }
int ngnet_rtc_active(void) { return 0; }
int ngnet_rtc_start(uint16_t port, const ngnet_server_events_t* e) { (void)port; ev = *e; ngnet_info("ngnet: built without WebRTC: no browsers"); return 0; }
void ngnet_rtc_poll(void) {}
void ngnet_rtc_stop(void) {}
void ngnet_rtc_offer(int m, int f, const char* id, const char* sdp, const char* ip) { (void)m,(void)f,(void)id,(void)sdp,(void)ip; }
int ngnet_server_count_from(uint32_t key, const conn_t* except) { (void)key,(void)except; return 0; }
int ngnet_server_count(void) { return 0; }
void ngnet_rtc_set_answer_hook(void (*fn)(const char*, const char*)) { (void)fn; }
conn_t* ngnet_rtc_test_peer(const char* ip, uint32_t d) { (void)ip,(void)d; return NULL; }
void ngnet_rtc_test_message(conn_t* c, uint8_t ch, const uint8_t* d, size_t n) { (void)c,(void)ch,(void)d,(void)n; }
void ngnet_rtc_test_close(conn_t* c) { (void)c; }
size_t ngnet_rtc_test_sent(conn_t* c, uint8_t* o, size_t s, int* ch, int* t) { (void)c,(void)o,(void)s,(void)ch,(void)t; return (size_t)-1; }
void rtcw_set_wake(void (*fn)(void)) { (void)fn; }
#endif

#ifdef NGNET_NO_MASTER
void ngnet_master_start(uint16_t p) { (void)p; }
void ngnet_master_tick(void) {}
void ngnet_master_stop(void) {}
void ngnet_master_hold(unsigned ms) { (void)ms; }
void ngnet_master_answer(int m, int f, const char* o, const char* s) { (void)m,(void)f,(void)o,(void)s; }
void ngnet_master_reject(int m, int f, const char* o, const char* r) { (void)m,(void)f,(void)o,(void)r; }
const char* ngnet_join_code(void) { return ""; }
int ngnet_master_listed(void) { return 0; }
char* ngnet_sign_body(const char* b) { (void)b; return NULL; }
const char* ngnet_public_key(void) { return ""; }
int ngnet_master_token_check(const uint8_t* n, size_t nl, const uint8_t* c, size_t cl, const uint8_t* s, size_t sl, const char** why) { (void)n,(void)nl,(void)c,(void)cl,(void)s,(void)sl; *why = "off"; return 0; }
void ngnet_token_key_set(const unsigned char* k) { (void)k; }
int ngnet_master_token_trusted(unsigned s) { (void)s; return 0; }
#endif
