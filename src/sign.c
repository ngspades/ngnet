/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 ngspades contributors */
/* The server's Ed25519 identity (in memory, or made once and kept in key_file) and the master's
   signed envelope {"key","body","sig"}. OpenSSL only. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include "internal.h"

static EVP_PKEY* key;
static char      key_b64[64];

int ngnet_b64(const unsigned char* in, size_t len, char* out, size_t size)
{
    if (4 * ((len + 2) / 3) + 1 > size) {
        return 0;
    }
    EVP_EncodeBlock((unsigned char*) out, in, (int) len);
    return 1;
}

static EVP_PKEY* make_key(void)
{
    EVP_PKEY*     k   = NULL;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, NULL);
    if (ctx == NULL || EVP_PKEY_keygen_init(ctx) <= 0 || EVP_PKEY_keygen(ctx, &k) <= 0) {
        k = NULL;
    }
    EVP_PKEY_CTX_free(ctx);
    return k;
}

FILE* ngnet_fopen_private(const char* path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return NULL;
    }
    FILE* f = fdopen(fd, "w");
    if (f == NULL) {
        close(fd);
    }
    return f;
}

/* the identity: in memory when path is empty (the default: a new key, so a
   new row id, at every start), else read from path or made and written
   there; a key that cannot be written is kept in memory for this run */
static EVP_PKEY* load_or_make(const char* path)
{
    if (path == NULL || path[0] == '\0') {
        EVP_PKEY* k = make_key();
        if (k != NULL) {
            ngnet_info("master: the server's key is in memory (no key_file): a new id on the list at every start");
        }
        return k;
    }
    EVP_PKEY* k = NULL;
    FILE*     f = fopen(path, "r");
    if (f != NULL) {
        k = PEM_read_PrivateKey(f, NULL, NULL, NULL);
        fclose(f);
        if (k == NULL || EVP_PKEY_get_id(k) != EVP_PKEY_ED25519) {
            ngnet_error("master: %s is not an Ed25519 key: move it away to make a new one", path);
            EVP_PKEY_free(k);
            return NULL;
        }
        return k;
    }
    k = make_key();
    if (k == NULL) {
        return NULL;
    }
    /* written 0600, aside and renamed: two servers starting together never read half a key */
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.%ld.tmp", path, (long) ngnet_unix_ms());
    FILE* o = ngnet_fopen_private(tmp);
    int ok = o != NULL && PEM_write_PrivateKey(o, k, NULL, NULL, 0, NULL, NULL);
    if (o != NULL) {
        fclose(o);
    }
    ok = ok && rename(tmp, path) == 0;
    if (!ok) {
        remove(tmp);
        ngnet_warn("master: cannot write %s: the key stays in memory (a new id on the list at every start)", path);
        return k;
    }
    ngnet_info("master: made the server's key (%s): it is this server's identity on the list", path);
    return k;
}

int ngnet_key_open(void)
{
    if (key != NULL) {
        return 1;
    }
    key = load_or_make(ngnet_config()->key_file);
    if (key == NULL) {
        return 0;
    }
    unsigned char raw[32];
    size_t        n = sizeof raw;
    if (EVP_PKEY_get_raw_public_key(key, raw, &n) <= 0 || !ngnet_b64(raw, n, key_b64, sizeof key_b64)) {
        EVP_PKEY_free(key);
        key = NULL;
        return 0;
    }
    return 1;
}

void ngnet_key_close(void)
{
    EVP_PKEY_free(key);
    key        = NULL;
    key_b64[0] = '\0';
}

const char* ngnet_public_key(void)
{
    return ngnet_key_open() ? key_b64 : "";
}

/* body is a JSON object text ending in '}' without "time": the time is added.
   Strictly increasing, so two calls in the same millisecond are never a replay. */
char* ngnet_sign_body(const char* body)
{
    static uint64_t last;
    if (!ngnet_key_open() || body == NULL) {
        return NULL;
    }
    uint64_t t = ngnet_unix_ms();
    if (t <= last) {
        t = last + 1;
    }
    last = t;
    size_t n = strlen(body);
    if (n < 2 || body[n - 1] != '}') {
        return NULL;
    }
    char* text = malloc(n + 40);
    if (text == NULL) {
        return NULL;
    }
    snprintf(text, n + 40, "%.*s%s\"time\":%llu}", (int) (n - 1), body, n > 2 ? "," : "", (unsigned long long) t);
    unsigned char sig[64];
    size_t        sig_len = sizeof sig;
    EVP_MD_CTX*   md      = EVP_MD_CTX_new();
    int           ok      = md != NULL && EVP_DigestSignInit(md, NULL, NULL, NULL, key) > 0 &&
              EVP_DigestSign(md, sig, &sig_len, (const unsigned char*) text, strlen(text)) > 0;
    EVP_MD_CTX_free(md);
    char sig_b64[96];
    char* out = NULL;
    if (ok && ngnet_b64(sig, sig_len, sig_b64, sizeof sig_b64)) {
        ngjb_t b = {0};
        ngjb_raw(&b, "{\"key\":");
        ngjb_str(&b, key_b64);
        ngjb_raw(&b, ",\"body\":");
        ngjb_str(&b, text);
        ngjb_raw(&b, ",\"sig\":");
        ngjb_str(&b, sig_b64);
        ngjb_raw(&b, "}");
        out = b.p;
    }
    free(text);
    return out;
}

/* ---- connect tokens ---- */
static unsigned char token_key[32];
static int           token_key_ok;
static uint64_t      token_key_at;

void ngnet_token_key_set(const unsigned char* k)
{
    memcpy(token_key, k, 32);
    token_key_ok = 1;
    token_key_at = ngnet_now_ns();
}

#define TOKEN_HEAD (4 + 1 + 32 + 8 + 1)

int ngnet_master_token_check(const uint8_t* nonce, size_t nonce_len, const uint8_t* cert, size_t cert_len,
                             const uint8_t* sig, size_t sig_len, const char** why)
{
    unsigned char own[32];
    size_t        own_len = sizeof own;
    if (cert == NULL || cert_len < TOKEN_HEAD || memcmp(cert, "SADT", 4) != 0 || cert[4] != 1) {
        *why = "format";
        return 0;
    }
    if (!ngnet_key_open() || EVP_PKEY_get_raw_public_key(key, own, &own_len) <= 0 || memcmp(cert + 5, own, 32) != 0) {
        *why = "server";
        return 0;
    }
    uint64_t expiry = 0;
    for (int i = 7; i >= 0; i--) {
        expiry = expiry << 8 | cert[37 + i];
    }
    if (expiry < ngnet_unix_ms() / 1000ULL) {
        *why = "expired";
        return 0;
    }
    if (cert[45] != nonce_len || cert_len != TOKEN_HEAD + nonce_len || memcmp(cert + TOKEN_HEAD, nonce, nonce_len) != 0) {
        *why = "nonce";
        return 0;
    }
    EVP_PKEY*   pub = token_key_ok ? EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, token_key, 32) : NULL;
    EVP_MD_CTX* md  = EVP_MD_CTX_new();
    int         ok  = pub != NULL && md != NULL && sig != NULL && sig_len == 64 &&
             EVP_DigestVerifyInit(md, NULL, NULL, NULL, pub) > 0 && EVP_DigestVerify(md, sig, sig_len, cert, cert_len) == 1;
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(pub);
    if (!ok) {
        *why = "signature";
        return 0;
    }
    return 1;
}

int ngnet_master_token_trusted(unsigned seconds)
{
    return token_key_ok && ngnet_now_ns() - token_key_at <= (uint64_t) seconds * 1000000000ULL;
}
