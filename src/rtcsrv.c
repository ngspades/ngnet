/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The browsers' transport, generalised from the server's Net/WebRtc.c:
   libdatachannel, every peer on one UDP port (ICE UDP mux). A browser joins
   a listed server by WebRTC direct: it builds this server's answer from the
   master's row (address, webrtc_port, dtls_fingerprint) and its first STUN
   request makes the peer (rtcw_direct_listen); a friend's match takes offers
   from its room (room.c), answered through it. Two DataChannels the browser
   opens, "reliable" (channel 0) and
   "unreliable" (channel 1); text messages are control ("connect <n>",
   "disconnect <reason>"), binary ones are game packets, one a message.
   libdatachannel calls back on threads of its own: every callback only queues
   an event, and ngnet_rtc_poll hands them to the program on its tick. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include "internal.h"
#include "rtcpeer.h"

#define ANSWER_NS  (8ULL * 1000000000ULL)  /* the browser waits 10 s */
#define CONNECT_NS (20ULL * 1000000000ULL) /* answer to "connect" */
#define FLUSH_NS   (2ULL * 1000000000ULL)
#define MAX_MESSAGE 16384
#define MAX_PENDING 32
/* WebRTC direct: the offer id of a browser's ufrag, and how many of its peers one address may have joining at once */
#define DIRECT_PREFIX "direct:"
#define DIRECT_PER_ADDRESS 4

typedef struct rtc_peer
{
    conn_t   conn;
    uint32_t id;
    char     offer_id[64];
    uint64_t created, close_at;
    uint8_t  answered, connected, open_mask, closing, close_event, dead, warned_size, fake;
    struct rtc_peer* next;
    /* test peers: what was "sent" */
    struct fake_msg { uint8_t* d; size_t n; int ch, text; struct fake_msg* next; } *sent, **sent_tail;
} rtc_peer_t;

static rtc_peer_t*          peers;
static uint16_t             rtc_port;
static char                 fingerprint[160];
static ngnet_server_events_t ev;
static int                  fake_mode;

uint16_t ngnet_webrtc_port(void)
{
    return rtc_port;
}

const char* ngnet_rtc_fingerprint(void)
{
    return fingerprint;
}

int ngnet_rtc_active(void)
{
    return rtc_port != 0 || fake_mode;
}

/* ---- the conn_t of a peer ---- */

static int rtc_send(conn_t* conn, uint8_t channel, const uint8_t* data, size_t len, int reliable)
{
    (void) reliable; /* the channel says it */
    rtc_peer_t* p = conn->handle;
    if (p->closing || p->dead) {
        return -1;
    }
    if (len > MAX_MESSAGE && !p->warned_size) {
        p->warned_size = 1;
        ngnet_event("webrtc", "action=too_big peer=%u len=%zu", p->id, len);
    }
    if (p->fake) {
        struct fake_msg* m = calloc(1, sizeof *m);
        m->d = malloc(len + 1);
        memcpy(m->d, data, len);
        m->n  = len;
        m->ch = channel;
        *p->sent_tail = m;
        p->sent_tail  = &m->next;
        return 0;
    }
    return rtcw_send(p->id, channel, data, len, 0);
}

static void rtc_disconnect(conn_t* conn, uint32_t reason, conn_close_t how)
{
    rtc_peer_t* p = conn->handle;
    if (p->closing || p->dead) {
        return;
    }
    char text[32];
    int  n = snprintf(text, sizeof text, "disconnect %u", (unsigned) reason);
    if (p->fake) {
        struct fake_msg* m = calloc(1, sizeof *m);
        m->d = malloc((size_t) n + 1);
        memcpy(m->d, text, (size_t) n);
        m->n    = (size_t) n;
        m->text = 1;
        *p->sent_tail = m;
        p->sent_tail  = &m->next;
    } else {
        rtcw_send(p->id, 0, text, (size_t) n, 1);
    }
    p->closing     = 1;
    p->close_at    = ngnet_now_ns();
    p->close_event = how != CONN_CLOSE_NOW;
    ngnet_event("webrtc", "action=closing peer=%u reason=%u how=%s", p->id, (unsigned) reason,
                how == CONN_CLOSE_NOW ? "now" : (how == CONN_CLOSE_LATER ? "later" : "close"));
}

static uint32_t rtc_rtt(const conn_t* conn)
{
    const rtc_peer_t* p = conn->handle;
    return p->dead || p->fake ? 0 : rtcw_rtt(p->id);
}

static size_t rtc_pending(const conn_t* conn)
{
    const rtc_peer_t* p = conn->handle;
    return p->dead || p->fake ? 0 : rtcw_buffered(p->id);
}

static const conn_transport_t transport = {"webrtc", rtc_send, rtc_disconnect, rtc_rtt, rtc_pending};

int ngnet_server_count_from(uint32_t key, const conn_t* except)
{
    int n = 0;
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        if (&p->conn != except && p->connected && !p->closing && !p->dead && p->conn.key == key) {
            n++;
        }
    }
    return n;
}

int ngnet_server_count(void)
{
    int n = 0;
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        n += p->connected && !p->closing && !p->dead;
    }
    return n;
}

/* ---- the DTLS certificate: one for every peer; in memory by default, or
   kept in cert_file so the fingerprint the master lists stays the same
   across restarts ---- */

static int load_cert(const char* path, X509** cert_out, EVP_PKEY** key_out)
{
    FILE* f = fopen(path, "r");
    if (f == NULL) {
        return 0;
    }
    X509*     cert = PEM_read_X509(f, NULL, NULL, NULL);
    EVP_PKEY* key  = cert != NULL ? PEM_read_PrivateKey(f, NULL, NULL, NULL) : NULL;
    fclose(f);
    time_t week = time(NULL) + 7 * 24 * 3600;
    if (cert == NULL || key == NULL || X509_check_private_key(cert, key) != 1 ||
        X509_cmp_time(X509_get0_notAfter(cert), &week) <= 0)
    {
        X509_free(cert);
        EVP_PKEY_free(key);
        return 0;
    }
    *cert_out = cert;
    *key_out  = key;
    return 1;
}

/* a self-signed P-256 certificate and its key, in memory */
static int gen_cert(X509** cert_out, EVP_PKEY** key_out)
{
    EVP_PKEY* key  = EVP_EC_gen("P-256");
    X509*     cert = X509_new();
    int       ok   = key != NULL && cert != NULL;
    if (ok) {
        unsigned char serial[8];
        FILE*         r = fopen("/dev/urandom", "rb");
        if (r == NULL || fread(serial, 1, sizeof serial, r) != sizeof serial) {
            for (size_t i = 0; i < sizeof serial; i++) {
                serial[i] = (unsigned char) (ngnet_now_ns() >> (i * 4));
            }
        }
        if (r != NULL) {
            fclose(r);
        }
        serial[0] &= 0x7F;
        BIGNUM* bn = BN_bin2bn(serial, sizeof serial, NULL);
        BN_to_ASN1_INTEGER(bn, X509_get_serialNumber(cert));
        BN_free(bn);
        X509_set_version(cert, 2);
        X509_gmtime_adj(X509_getm_notBefore(cert), -3600);
        X509_gmtime_adj(X509_getm_notAfter(cert), 365L * 24 * 3600);
        X509_set_pubkey(cert, key);
        X509_NAME* name = X509_get_subject_name(cert);
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char*) "ngnet", -1, -1, 0);
        X509_set_issuer_name(cert, name);
        ok = X509_sign(cert, key, EVP_sha256()) > 0;
    }
    if (!ok) {
        X509_free(cert);
        EVP_PKEY_free(key);
        return 0;
    }
    *cert_out = cert;
    *key_out  = key;
    return 1;
}

/* writes cert and key to path (aside, then renamed) */
static int save_cert(const char* path, X509* cert, EVP_PKEY* key)
{
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.%ld.tmp", path, (long) getpid());
    FILE* f  = ngnet_fopen_private(tmp); /* it holds the private key */
    int   ok = f != NULL && PEM_write_X509(f, cert) && PEM_write_PrivateKey(f, key, NULL, NULL, 0, NULL, NULL);
    if (f != NULL) {
        fclose(f);
    }
    ok = ok && rename(tmp, path) == 0;
    if (!ok) {
        remove(tmp);
    }
    return ok;
}

static char* pem(X509* cert, EVP_PKEY* key)
{
    BIO* bio = BIO_new(BIO_s_mem());
    if (bio == NULL) {
        return NULL;
    }
    int   ok   = cert != NULL ? PEM_write_bio_X509(bio, cert) : PEM_write_bio_PrivateKey(bio, key, NULL, NULL, 0, NULL, NULL);
    char* data = NULL;
    long  len  = ok ? BIO_get_mem_data(bio, &data) : 0;
    char* out  = len > 0 ? malloc((size_t) len + 1) : NULL;
    if (out != NULL) {
        memcpy(out, data, (size_t) len);
        out[len] = '\0';
    }
    BIO_free(bio);
    return out;
}

static void make_fingerprint(X509* cert)
{
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int  n = 0;
    fingerprint[0]  = '\0';
    if (!X509_digest(cert, EVP_sha256(), md, &n)) {
        return;
    }
    size_t at = (size_t) snprintf(fingerprint, sizeof fingerprint, "sha-256 ");
    for (unsigned int i = 0; i < n && at + 4 < sizeof fingerprint; i++) {
        at += (size_t) snprintf(fingerprint + at, sizeof fingerprint - at, i ? ":%02X" : "%02X", md[i]);
    }
}

static void rtc_log(int warning, const char* message)
{
    if (warning) {
        ngnet_warn("webrtc: %s", message);
    } else {
        ngnet_info("webrtc: %s", message);
    }
}

int ngnet_rtc_start(uint16_t game_port, const ngnet_server_events_t* events)
{
    ev           = *events;
    ngnet_cfg_t* c = ngnet_config();
    if (c->webrtc_off) {
        ngnet_info("webrtc: off (webrtc = 0): the server takes native players only");
        return 0;
    }
    long port    = c->webrtc_port > 0 ? c->webrtc_port : (long) game_port + 1;
    if (port <= 0 || port > 65535) {
        ngnet_warn("webrtc: port %ld is not a port: no browser can join", port);
        return 0;
    }
    ngnet_ice_t ice_cfg[NGNET_MAX_ICE];
    size_t      n_ice = ngnet_ice_list(ice_cfg, NGNET_MAX_ICE);
    if (c->turn[0] && !c->turn_username[0]) {
        ngnet_warn("webrtc: TURN without turn_username / turn_credential: most relays refuse it");
    }
    rtcw_ice_t ice[NGNET_MAX_ICE];
    char       ice_text[600] = "";
    size_t     at            = 0;
    for (size_t i = 0; i < n_ice; i++) {
        ice[i].url        = ice_cfg[i].url;
        ice[i].username   = ice_cfg[i].username;
        ice[i].credential = ice_cfg[i].credential;
        int n = snprintf(ice_text + at, sizeof ice_text - at, "%s%s", i ? ", " : "", ice_cfg[i].url);
        if (n > 0 && at + (size_t) n < sizeof ice_text) {
            at += (size_t) n;
        }
    }
    X509*     cert = NULL;
    EVP_PKEY* key  = NULL;
    /* cert_file empty (the default): a certificate in memory, made at every
       start; else read from it, or made and written there (kept in memory
       for this run when it cannot be written) */
    if (c->cert_file[0] == '\0' || !load_cert(c->cert_file, &cert, &key)) {
        if (gen_cert(&cert, &key)) {
            if (c->cert_file[0] == '\0') {
                ngnet_info("webrtc: the DTLS certificate is in memory (no cert_file)");
            } else if (save_cert(c->cert_file, cert, key)) {
                ngnet_info("webrtc: made a DTLS certificate (%s)", c->cert_file);
            } else {
                ngnet_warn("webrtc: cannot write %s: the DTLS certificate stays in memory", c->cert_file);
            }
        }
    }
    char* cert_pem = cert != NULL ? pem(cert, NULL) : NULL;
    char* key_pem  = key != NULL ? pem(NULL, key) : NULL;
    char  err[256] = "";
    if (cert_pem == NULL || key_pem == NULL) {
        snprintf(err, sizeof err, "no DTLS certificate");
    } else {
        make_fingerprint(cert);
        if (rtcw_init((uint16_t) port, ice, n_ice, cert_pem, key_pem, c->bind_address, rtc_log, err, sizeof err)) {
            rtc_port = (uint16_t) port;
        }
    }
    X509_free(cert);
    EVP_PKEY_free(key);
    free(cert_pem);
    free(key_pem);
    if (rtc_port == 0) {
        ngnet_warn("webrtc: not started (%s): no browser can join", err);
        return 0;
    }
    ngnet_info("WebRTC (browsers) on UDP port %u, ICE servers: %s", (unsigned) rtc_port, n_ice ? ice_text : "none");
    ngnet_info("WebRTC certificate: %s", fingerprint);
    /* WebRTC direct: a browser that read this server's address, port and
       fingerprint in a master's list connects with no offer at all */
    if (!rtcw_direct_listen(rtc_port, c->bind_address, err, sizeof err)) {
        ngnet_warn("webrtc: no direct joins (%s): browsers join through a room only", err);
    }
    return 1;
}

/* ---- offers ---- */

static int pending_count(void)
{
    int n = 0;
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        n += !p->connected && !p->dead;
    }
    return n;
}

static void (*answer_hook)(const char* offer_id, const char* sdp);

/* an offer's answer goes back the way it came: the match's room on the
   public relays (room.c), or a test's hook. A direct join has none (its
   peers are answered) */
static void do_answer(const char* offer_id, const char* sdp)
{
    if (ngnet_room_offer(offer_id)) {
        ngnet_room_answer(offer_id, sdp);
    } else if (answer_hook != NULL) {
        answer_hook(offer_id, sdp);
    }
}

static void do_reject(const char* offer_id, const char* why)
{
    if (ngnet_room_offer(offer_id)) {
        ngnet_room_reject(offer_id, why);
    }
}

/* a room's friend has no address until ICE found it: a key of its own
   meanwhile (FNV-1a of the offer's id), never 0, which every one of them
   would share and so count against one address's limit */
static uint32_t offer_key(const char* offer_id)
{
    uint32_t h = 2166136261u;
    for (const char* c = offer_id; *c; c++) {
        h = (h ^ (uint8_t) *c) * 16777619u;
    }
    return h | 1u;
}

/* "1.2.3.4:5678", "2804:...:6229:5678" or "[::1]:5678" (libdatachannel's remoteAddress) -> the address alone */
static void host_part(const char* remote, char* out, size_t size)
{
    const char* start = remote;
    size_t      n;
    if (*start == '[') {
        start++;
        const char* end = strchr(start, ']');
        n               = end != NULL ? (size_t) (end - start) : strlen(start);
    } else {
        /* libdatachannel writes "address:port" for IPv6 as well, without
           brackets: the port is always after the last colon */
        const char* colon = strrchr(start, ':');
        n                 = colon != NULL ? (size_t) (colon - start) : strlen(start);
    }
    if (n >= size) {
        n = size - 1;
    }
    memcpy(out, start, n);
    out[n] = '\0';
}

static int parse_v4(const char* ip, uint8_t ip4[4])
{
    unsigned a[4];
    char     tail;
    memset(ip4, 0, 4);
    if (sscanf(ip, "%u.%u.%u.%u%c", &a[0], &a[1], &a[2], &a[3], &tail) != 4) {
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        if (a[i] > 255) {
            return 0;
        }
        ip4[i] = (uint8_t) a[i];
    }
    return 1;
}
void ngnet_rtc_set_answer_hook(void (*fn)(const char*, const char*))
{
    answer_hook = fn;
}

static rtc_peer_t* new_peer(uint32_t id, const char* ip, int v4, const uint8_t ip4[4], uint32_t key)
{
    rtc_peer_t* p = calloc(1, sizeof *p);
    if (p == NULL) {
        return NULL;
    }
    p->id             = id;
    p->created        = ngnet_now_ns();
    p->conn.transport = &transport;
    p->conn.handle    = p;
    p->conn.family    = v4 ? 4 : 6;
    memcpy(p->conn.ip4, ip4, 4);
    snprintf(p->conn.address, sizeof p->conn.address, "%s", ip);
    p->conn.key = key;
    p->next     = peers;
    peers       = p;
    return p;
}

void ngnet_rtc_offer(const char* offer_id, const char* sdp, const char* ip)
{
    const char* why    = NULL;
    uint8_t     ip4[4] = {0, 0, 0, 0};
    int         v4     = parse_v4(ip, ip4);
    if (rtc_port == 0) {
        why = "this server takes no browsers now";
    } else if (*ip && !v4 && !ngnet_config()->ipv6) {
        why = "this server takes IPv4 players only";
    } else if (ev.offer != NULL && ev.offer(ev.user, ip, &why) != 0) {
        if (why == NULL) {
            why = "refused";
        }
    } else if (pending_count() >= MAX_PENDING) {
        why = "too many joining, try again";
    }
    char     err[256] = "";
    uint32_t id       = why == NULL ? rtcw_peer_create(sdp, err, sizeof err) : 0;
    if (why == NULL && id == 0) {
        why = "bad offer";
        ngnet_warn("webrtc: offer %s refused: %s", offer_id, err);
    }
    if (why != NULL) {
        ngnet_event("webrtc", "action=offer offer=%s ip=%s ok=0 why=\"%s\"", offer_id, ip, why);
        do_reject(offer_id, why);
        return;
    }
    rtc_peer_t* p = new_peer(id, ip, v4, ip4, *ip ? conn_key_of(ip) : offer_key(offer_id));
    if (p == NULL) {
        rtcw_close(id);
        do_reject(offer_id, "server error");
        return;
    }
    snprintf(p->offer_id, sizeof p->offer_id, "%s", offer_id);
    ngnet_event("webrtc", "action=offer offer=%s ip=%s ok=1 peer=%u", offer_id, ip, id);
}

/* WebRTC direct (rtcw_direct_listen): a browser's first STUN request,
   "<ufrag>\n<address>\n<port>". Its address is known before anything is
   made, so bans and the limits are read now; the peer answers nothing (the
   browser built this server's answer itself) */
static void on_direct(const char* line)
{
    char        ufrag[260], ip[64];
    unsigned    port = 0;
    const char* a    = strchr(line, '\n');
    const char* b    = a != NULL ? strchr(a + 1, '\n') : NULL;
    if (a == NULL || b == NULL || (size_t) (a - line) >= sizeof ufrag || (size_t) (b - a - 1) >= sizeof ip ||
        sscanf(b + 1, "%u", &port) != 1 || port == 0 || port > 65535)
    {
        return;
    }
    memcpy(ufrag, line, (size_t) (a - line));
    ufrag[a - line] = '\0';
    memcpy(ip, a + 1, (size_t) (b - a - 1));
    ip[b - a - 1] = '\0';

    char offer_id[64];
    snprintf(offer_id, sizeof offer_id, DIRECT_PREFIX "%.48s", ufrag);
    /* the browser repeats its request until it is answered: one peer */
    int      from_here = 0;
    uint32_t key       = conn_key_of(ip);
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        if (!p->dead && !strcmp(p->offer_id, offer_id)) {
            return;
        }
        from_here += !p->dead && !p->connected && p->conn.key == key;
    }
    uint8_t     ip4[4];
    int         v4  = parse_v4(ip, ip4);
    const char* why = NULL;
    if (!v4 && !ngnet_config()->ipv6) {
        why = "this server takes IPv4 players only";
    } else if (ev.offer != NULL && ev.offer(ev.user, ip, &why) != 0) {
        if (why == NULL) {
            why = "refused";
        }
    } else if (pending_count() >= MAX_PENDING || from_here >= DIRECT_PER_ADDRESS) {
        why = "too many joining";
    }
    if (why != NULL) {
        /* nothing to send back: its STUN request goes unanswered and the
           browser gives up (it says "no response") */
        ngnet_event("webrtc", "action=direct ip=%s ok=0 why=\"%s\"", ip, why);
        return;
    }
    char     err[256] = "";
    uint32_t id       = rtcw_peer_create_direct(ufrag, ip, (uint16_t) port, err, sizeof err);
    if (id == 0) {
        ngnet_warn("webrtc: direct join from %s refused: %s", ip, err);
        return;
    }
    rtc_peer_t* p = new_peer(id, ip, v4, ip4, key);
    if (p == NULL) {
        rtcw_close(id);
        return;
    }
    p->answered = 1; /* nothing waits for an answer */
    snprintf(p->offer_id, sizeof p->offer_id, "%s", offer_id);
    ngnet_event("webrtc", "action=direct ip=%s ok=1 peer=%u", ip, id);
}

/* ---- events ---- */

static rtc_peer_t* find_peer(uint32_t id)
{
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        if (p->id == id && !p->dead && !p->fake) {
            return p;
        }
    }
    return NULL;
}

static void gone(rtc_peer_t* p, int tell, const char* why)
{
    if (p->dead) {
        return;
    }
    if (!p->fake) {
        rtcw_close(p->id);
    }
    p->dead = 1;
    ngnet_event("webrtc", "action=closed peer=%u why=%s", p->id, why);
    if (tell && p->connected && ev.closed != NULL) {
        ev.closed(ev.user, &p->conn);
    }
}

static void on_text(rtc_peer_t* p, const char* text)
{
    unsigned long data;
    char          tail;
    if (strncmp(text, "disconnect", 10) == 0 && p->connected) {
        gone(p, 1, "peer_disconnect");
        return;
    }
    if (strncmp(text, "connect ", 8) != 0 || p->connected || sscanf(text + 8, "%lu%c", &data, &tail) != 1) {
        ngnet_event("webrtc", "action=text_ignored peer=%u connected=%u", p->id, p->connected);
        return;
    }
    /* a room's friend came with no address (room.c): ICE found it, and
       bans and the per-address limit read it from now on */
    if (!p->conn.address[0] && !p->fake) {
        char remote[96], ip[64];
        rtcw_remote_address(p->id, remote, sizeof remote);
        if (remote[0]) {
            uint8_t ip4[4];
            host_part(remote, ip, sizeof ip);
            int v4 = parse_v4(ip, ip4);
            snprintf(p->conn.address, sizeof p->conn.address, "%s", ip);
            p->conn.family = v4 ? 4 : 6;
            memcpy(p->conn.ip4, ip4, 4);
            if (conn_key_of(ip) != 0) {
                p->conn.key = conn_key_of(ip);
            }
            const char* why = NULL;
            if (ev.offer != NULL && ev.offer(ev.user, ip, &why) != 0) {
                ngnet_event("webrtc", "action=refused peer=%u ip=%s why=\"%s\"", p->id, ip, why ? why : "refused");
                gone(p, 0, "refused");
                return;
            }
        }
    }
    p->connected = 1;
    ngnet_event("webrtc", "action=connected peer=%u ip=%s data=%lu channels=%u", p->id, p->conn.address, data,
                p->open_mask);
    if (ev.connect != NULL) {
        ev.connect(ev.user, &p->conn, (uint32_t) data);
    }
}

static void on_event(rtcw_event_t* e)
{
    rtc_peer_t* p = find_peer(e->peer);
    if (p == NULL) {
        return;
    }
    switch (e->kind) {
        case RTCW_GATHERED:
        {
            if (p->answered) {
                break;
            }
            char* sdp = rtcw_local_sdp(p->id);
            if (sdp == NULL) {
                do_reject(p->offer_id, "server error");
                gone(p, 0, "no_answer");
                break;
            }
            p->answered = 1;
            if (getenv("NGNET_RTC_LOG")) {
                ngnet_info("answer sdp:\n%s", sdp);
            }
            do_answer(p->offer_id, sdp);
            ngnet_event("webrtc", "action=answer peer=%u offer=%s after_ms=%llu", p->id, p->offer_id,
                        (unsigned long long) ((ngnet_now_ns() - p->created) / 1000000ULL));
            free(sdp);
            break;
        }
        case RTCW_CHANNEL_OPEN:
            if (!(p->open_mask & (1u << e->channel))) {
                p->open_mask |= (uint8_t) (1u << e->channel);
                ngnet_event("webrtc", "action=channel peer=%u channel=%u", p->id, e->channel);
            }
            break;
        case RTCW_MESSAGE:
            if (p->closing) {
                break;
            }
            if (e->text) {
                on_text(p, (const char*) e->data);
            } else if (p->connected && ev.receive != NULL) {
                ev.receive(ev.user, &p->conn, e->channel, e->data, e->len);
            }
            break;
        case RTCW_CLOSED:
            gone(p, 1, e->why);
            break;
    }
}

static int flushed(rtc_peer_t* p, uint64_t now)
{
    uint64_t waited = now - p->close_at;
    if (p->fake) {
        return 1;
    }
    return waited > FLUSH_NS || (waited > 250ULL * 1000000ULL && rtcw_buffered(p->id) == 0);
}

static void free_sent(rtc_peer_t* p)
{
    while (p->sent != NULL) {
        struct fake_msg* m = p->sent;
        p->sent            = m->next;
        free(m->d);
        free(m);
    }
}

void ngnet_rtc_poll(void)
{
    if (rtc_port != 0) {
        rtcw_event_t e;
        while (rtcw_poll(&e)) {
            if (e.kind == RTCW_INCOMING) {
                if (e.data != NULL) {
                    on_direct((const char*) e.data);
                }
            } else {
                on_event(&e);
            }
            free(e.data);
        }
    }
    uint64_t     now = ngnet_now_ns();
    rtc_peer_t** at  = &peers;
    while (*at != NULL) {
        rtc_peer_t* p = *at;
        if (p->fake) {
            if (!p->dead && p->closing) {
                gone(p, p->close_event, "server");
            }
        } else if (!p->dead && !p->answered && now - p->created > ANSWER_NS) {
            do_reject(p->offer_id, "the server could not answer in time");
            gone(p, 0, "answer_timeout");
        } else if (!p->dead && !p->connected && !p->closing && now - p->created > CONNECT_NS) {
            gone(p, 0, "no_connect");
        } else if (!p->dead && p->closing && flushed(p, now)) {
            gone(p, p->close_event, "server");
        }
        if (p->dead && (ev.in_use == NULL || !ev.in_use(ev.user, &p->conn))) {
            *at = p->next;
            free_sent(p);
            free(p);
            continue;
        }
        at = &p->next;
    }
}

void ngnet_rtc_stop(void)
{
    /* goodbye to every open browser, then close */
    for (rtc_peer_t* p = peers; p != NULL; p = p->next) {
        if (p->connected && !p->closing && !p->dead && !p->fake) {
            rtcw_send(p->id, 0, "disconnect 0", 12, 1);
        }
    }
    if (rtc_port != 0) {
        ngnet_sleep_ms(50);
        rtcw_shutdown();
    }
    while (peers != NULL) {
        rtc_peer_t* p = peers;
        peers         = p->next;
        free_sent(p);
        free(p);
    }
    rtc_port  = 0;
    fake_mode = 0;
}

/* ---- test hooks: peers that never touch libdatachannel ---- */

conn_t* ngnet_rtc_test_peer(const char* ip, uint32_t connect_data)
{
    fake_mode = 1;
    uint8_t         ip4[4];
    int             v4   = parse_v4(ip, ip4);
    static uint32_t next = 1u << 30;
    rtc_peer_t*     p    = new_peer(next++, ip, v4, ip4, conn_key_of(ip));
    p->fake              = 1;
    p->sent_tail         = &p->sent;
    p->open_mask         = 3;
    p->connected         = 1;
    p->answered          = 1;
    if (ev.connect != NULL) {
        ev.connect(ev.user, &p->conn, connect_data);
    }
    return &p->conn;
}

/* the offer gate alone: 0 when a browser at ip would be let in */
int ngnet_rtc_test_gate(const char* ip, const char** why)
{
    *why = NULL;
    return ev.offer != NULL ? ev.offer(ev.user, ip, why) : 0;
}

void ngnet_rtc_test_message(conn_t* conn, uint8_t channel, const uint8_t* data, size_t len)
{
    rtc_peer_t* p = conn->handle;
    if (!p->dead && !p->closing && ev.receive != NULL) {
        ev.receive(ev.user, conn, channel, data, len);
    }
}

void ngnet_rtc_test_close(conn_t* conn)
{
    gone(conn->handle, 1, "test");
}

size_t ngnet_rtc_test_sent(conn_t* conn, uint8_t* out, size_t size, int* channel, int* text)
{
    rtc_peer_t* p = conn->handle;
    struct fake_msg* m = p->sent;
    if (m == NULL) {
        return (size_t) -1;
    }
    p->sent = m->next;
    if (p->sent == NULL) {
        p->sent_tail = &p->sent;
    }
    size_t n = m->n < size ? m->n : size;
    memcpy(out, m->d, n);
    *channel = m->ch;
    *text    = m->text;
    free(m->d);
    size_t full = m->n;
    free(m);
    return full;
}
