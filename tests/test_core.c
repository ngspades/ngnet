/* SPDX-License-Identifier: MIT */
/* ngnet_set / environment, the JSON reader, the classic announce parser, the signed envelope, the list reader. */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/evp.h>

#include "check.h"
#include "internal.h"
#include "ngnet/masterlist.h"
#include "ngnet/p2p.h"
#include "ngnet/transport.h"

static void test_set(void)
{
    CHECK(ngnet_set("nope", "x") == -1);
    CHECK(ngnet_set("name", "Alpha") == 0);
    CHECK_STR(ngnet_get("name"), "Alpha");
    /* the default master, then the first set replaces it and the next add */
    CHECK_STR(ngnet_get("master"), NGNET_DEFAULT_MASTER);
    CHECK(ngnet_set("master", "https://a.example/") == 0);
    CHECK(ngnet_set("master", "https://b.example") == 0);
    CHECK_STR(ngnet_get("master"), "https://a.example https://b.example");
    CHECK(ngnet_set("webrtc_port", "40001") == 0);
    CHECK_STR(ngnet_get("webrtc_port"), "40001");
    CHECK_STR(ngnet_get("webrtc"), "1");
    CHECK(ngnet_set("webrtc", "0") == 0);
    CHECK_STR(ngnet_get("webrtc"), "0");
    CHECK(ngnet_set("webrtc", "1") == 0);
    CHECK(ngnet_set("max_players", "16") == 0);
    CHECK(ngnet_eff_max_players() == 16);
    /* the environment wins */
    setenv("NGNET_NAME", "From env", 1);
    setenv("NGNET_MASTER", "https://c.example, https://d.example", 1);
    CHECK_STR(ngnet_get("name"), "From env");
    CHECK_STR(ngnet_get("master"), "https://c.example https://d.example");
    unsetenv("NGNET_NAME");
    unsetenv("NGNET_MASTER");
    /* clipping on a UTF-8 boundary: the master refuses a name over 64 bytes, a map over 32, a mode over 16 */
    char big[200];
    memset(big, 'a', sizeof big);
    big[199] = 0;
    ngnet_set("name", big);
    CHECK(strlen(ngnet_get("name")) == 64);
    char utf[80] = "";
    for (int i = 0; i < 20; i++) {
        strcat(utf, "\xC3\xA9"); /* e acute, 2 bytes */
    }
    ngnet_set("mode", utf);
    CHECK(strlen(ngnet_get("mode")) == 16);
    ngnet_set("mode", "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC"); /* 6 x 3 bytes: 18 */
    CHECK(strlen(ngnet_get("mode")) == 15);
    /* the protocol label: ^[0-9A-Za-z._-]{1,16}$ */
    ngnet_set("protocol", "0.75 beta/1");
    CHECK_STR(ngnet_get("protocol"), "0.75_beta_1");
    ngnet_set("protocol", "a-very-long-protocol-label");
    CHECK(strlen(ngnet_get("protocol")) == 16);
    /* ICE servers from stun / turn */
    ngnet_set("stun", "stun:s1:3478, s2:3478");
    ngnet_set("turn", "turn:t:3478");
    ngnet_set("turn_username", "u");
    ngnet_set("turn_credential", "p");
    ngnet_ice_t ice[8];
    size_t n = ngnet_ice_list(ice, 8);
    CHECK(n == 3);
    CHECK_STR(ice[1].url, "stun:s2:3478");
    CHECK_STR(ice[2].url, "turn:t:3478");
    CHECK_STR(ice[2].username, "u");
    CHECK(ice[0].username[0] == 0);
    /* the room's keys */
    CHECK_STR(ngnet_get("room_app"), NGNET_ROOM_APP);
    CHECK(ngnet_get("join_password") == NULL);
    CHECK(ngnet_set("join_code", "hk4m-7trw") == 0);
    CHECK(ngnet_set("join_password", "secret") == 0);
    CHECK(ngnet_set("room_app", "mygame") == 0);
    CHECK(ngnet_set("relays", "wss://a.example wss://b.example") == 0);
    CHECK_STR(ngnet_get("join_code"), "hk4m-7trw");
    CHECK_STR(ngnet_get("join_password"), "secret");
    CHECK_STR(ngnet_get("room_app"), "mygame");
    CHECK_STR(ngnet_get("relays"), "wss://a.example wss://b.example");
    setenv("NGNET_JOIN_PASSWORD", "from env", 1);
    CHECK_STR(ngnet_get("join_password"), "from env");
    unsetenv("NGNET_JOIN_PASSWORD");
    ngnet_set("join_code", "");
    ngnet_set("join_password", "");
    ngnet_set("room_app", "");
    ngnet_set("relays", "");
    CHECK_STR(ngnet_get("room_app"), NGNET_ROOM_APP);
    CHECK(ngnet_set("unlisted", "true") == 0);
    CHECK_STR(ngnet_get("unlisted"), "1");
    ngnet_set("unlisted", "0");
    /* the new errors' texts */
    CHECK_STR(ngnet_error_string(NGNET_ERR_WRONG_PASSWORD), "Wrong password");
    CHECK_STR(ngnet_error_string(NGNET_ERR_NO_RELAY), "No relay could be reached: check the connection");
}

static void test_json(void)
{
    const char* t = "{\"a\":[1,2.5,\"x\\u00e9\\n\"],\"b\":{\"c\":true,\"d\":null},\"e\":\"q\\\"z\"}";
    ngj_t* j = ngj_parse(t, strlen(t));
    CHECK(j != NULL);
    CHECK(ngj_count(ngj_get(j, "a")) == 3);
    CHECK_STR(ngj_at(ngj_get(j, "a"), 2)->str, "x\xC3\xA9\n");
    CHECK(ngj_bool(ngj_get(j, "b"), "c", 0) == 1);
    CHECK_STR(ngj_str(j, "e"), "q\"z");
    CHECK(ngj_get(j, "b")->rawlen == strlen("{\"c\":true,\"d\":null}"));
    ngj_free(j);
    CHECK(ngj_parse("{\"a\":", 5) == NULL);
    ngjb_t b = {0};
    ngjb_str(&b, "a\"b\\c\n");
    CHECK_STR(b.p, "\"a\\\"b\\\\c\\u000a\"");
    ngjb_free(&b);
}

static void test_classic(void)
{
    uint8_t pkt[64] = {32, 0x77, 0x7F}; /* 32 players, port 0x7F77 = 32631 */
    size_t  n       = 3;
    memcpy(pkt + n, "My server\0ctf\0hallway\0", 22);
    n += 22;
    int  max, port;
    char name[96], mode[32], map[48];
    CHECK(ngnet_classic_announce_parse(pkt, n, &max, &port, name, sizeof name, mode, sizeof mode, map, sizeof map));
    CHECK(max == 32 && port == 32631);
    CHECK_STR(name, "My server");
    CHECK_STR(mode, "ctf");
    CHECK_STR(map, "hallway");
    CHECK(!ngnet_classic_announce_parse(pkt, 4, &max, &port, name, sizeof name, mode, sizeof mode, map, sizeof map));
    uint8_t one[1] = {5};
    CHECK(!ngnet_classic_announce_parse(one, 1, &max, &port, name, sizeof name, mode, sizeof mode, map, sizeof map));
}

static int b64dec(const char* in, unsigned char* out, size_t cap)
{
    size_t n = strlen(in);
    if (n % 4 || n / 4 * 3 > cap) {
        return -1;
    }
    int len = EVP_DecodeBlock(out, (const unsigned char*) in, (int) n);
    if (len > 0 && n >= 1 && in[n - 1] == '=') {
        len--;
        if (n >= 2 && in[n - 2] == '=') {
            len--;
        }
    }
    return len;
}

/* no key_file (the default): the key lives in memory, a new one at every
   open; an unwritable key_file also falls back to memory */
static void test_sign_memory(void)
{
    ngnet_set("key_file", "");
    char first[64];
    snprintf(first, sizeof first, "%s", ngnet_public_key());
    CHECK(first[0] != '\0');
    char* env = ngnet_sign_body("{\"type\":\"announce\",\"name\":\"x\"}");
    CHECK(env != NULL);
    free(env);
    ngnet_key_close();
    CHECK(ngnet_public_key()[0] != '\0' && strcmp(ngnet_public_key(), first) != 0);
    ngnet_key_close();
    ngnet_set("key_file", "/nonexistent-ngnet-dir/ngnet.key");
    CHECK(ngnet_public_key()[0] != '\0');
    ngnet_key_close();
}

static void test_sign(void)
{
    char keyfile[] = "/tmp/ngnet-test-key-XXXXXX";
    int  fd        = mkstemp(keyfile);
    close(fd);
    remove(keyfile); /* made by the library */
    ngnet_set("key_file", keyfile);
    char* env = ngnet_sign_body("{\"type\":\"announce\",\"name\":\"x\"}");
    CHECK(env != NULL);
    char* env2 = ngnet_sign_body("{\"type\":\"announce\",\"name\":\"x\"}");
    CHECK(env2 != NULL && strcmp(env, env2) != 0); /* the same call twice is not a replay */
    free(env2);
    ngj_t* j = ngj_parse(env, strlen(env));
    CHECK(j != NULL);
    const char* key = ngj_str(j, "key");
    const char* body = ngj_str(j, "body");
    const char* sig = ngj_str(j, "sig");
    CHECK(key && body && sig);
    unsigned char raw[64], sg[96];
    CHECK(b64dec(key, raw, sizeof raw) == 32);
    CHECK(b64dec(sig, sg, sizeof sg) == 64);
    EVP_PKEY*   pub = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, raw, 32);
    EVP_MD_CTX* md  = EVP_MD_CTX_new();
    CHECK(pub && md && EVP_DigestVerifyInit(md, NULL, NULL, NULL, pub) > 0);
    CHECK(EVP_DigestVerify(md, sg, 64, (const unsigned char*) body, strlen(body)) == 1);
    /* a changed body must not verify */
    EVP_MD_CTX_free(md);
    md = EVP_MD_CTX_new();
    EVP_DigestVerifyInit(md, NULL, NULL, NULL, pub);
    CHECK(EVP_DigestVerify(md, sg, 64, (const unsigned char*) "{\"type\":\"leave\"}", 16) != 1);
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(pub);
    /* the body carries type and a Unix ms time, and parses as JSON */
    ngj_t* b = ngj_parse(body, strlen(body));
    CHECK(b && !strcmp(ngj_str(b, "type"), "announce"));
    double t = ngj_num(b, "time", 0);
    CHECK(t > 1.7e12 && t < 4e12);
    ngj_free(b);
    ngj_free(j);
    free(env);
    /* the key is kept: a second open gives the same identity */
    char first[64];
    snprintf(first, sizeof first, "%s", ngnet_public_key());
    ngnet_key_close();
    CHECK_STR(ngnet_public_key(), first);
    ngnet_key_close();
    remove(keyfile);
}

static int rows;
static void on_row(const ngnet_list_row_t* r, void* user)
{
    (void) user;
    if (rows == 0) {
        CHECK_STR(r->name, "Alpha");
        CHECK_STR(r->master, "https://m.example");
        CHECK(r->webrtc == 1);
        CHECK(r->webrtc_port == 32888);
        CHECK_STR(r->dtls_fingerprint, "sha-256 AB:CD");
        CHECK_STR(r->id, "9f86d081884c7d65");
        CHECK(r->info_json && strstr(r->info_json, "\"kind\""));
        CHECK(r->ice_json && r->ice_json[0] == '[');
        CHECK(r->players_current == 3 && r->players_max == 32);
    } else {
        CHECK(r->webrtc == 0 && r->webrtc_port == 0 && r->info_json == NULL && r->id[0] == 0);
    }
    rows++;
}

static void test_list(void)
{
    const char* json =
        "[{\"name\":\"Alpha\",\"identifier\":\"aos10://203.0.113.5:32887\",\"map\":\"hallway\",\"game_mode\":\"ctf\","
        "\"country\":\"BR\",\"latency\":0,\"players_current\":3,\"players_max\":32,\"last_updated\":1792500000,"
        "\"game_version\":\"1.0\",\"id\":\"9f86d081884c7d65\",\"webrtc\":true,\"webrtc_port\":32888,"
        "\"dtls_fingerprint\":\"sha-256 AB:CD\",\"info\":{\"kind\":\"info\"},"
        "\"ice_servers\":[{\"urls\":\"stun:x:1\"}]},"
        "{\"name\":\"B\",\"identifier\":\"aos://16777343:32887\",\"players_current\":0,\"players_max\":8},"
        "{\"name\":\"no identifier\"}]";
    CHECK(ngnet_list_parse(json, strlen(json), "https://m.example", on_row, NULL) == 2);
    CHECK(rows == 2);
    CHECK(ngnet_list_parse("{}", 2, "x", NULL, NULL) == -1);
    char url[200];
    ngnet_list_url("https://m.example/", url, sizeof url);
    CHECK_STR(url, "https://m.example/serverlist.json");
    ngnet_list_url("https://m.example/v1/servers", url, sizeof url);
    CHECK_STR(url, "https://m.example/serverlist.json");
    ngnet_list_url("http://services.buildandshoot.com/serverlist.json", url, sizeof url);
    CHECK_STR(url, "http://services.buildandshoot.com/serverlist.json");
    /* ICE rows to libdatachannel's URL form */
    char* ice[4];
    int   n = ngnet_ice_urls_from_json("[{\"urls\":\"stun:s:1\"},{\"urls\":\"turn:t:2\",\"username\":\"u\",\"credential\":\"p\"}]", ice, 4);
    CHECK(n == 2);
    CHECK_STR(ice[0], "stun:s:1");
    CHECK_STR(ice[1], "turn:u:p@t:2");
    for (int i = 0; i < n; i++) {
        free(ice[i]);
    }
    CHECK(transport_error_code() == NGNET_ERR_NONE);
}

/* the join code: Atyha's rule (spec/atyha-v1.md section 3) */
static void test_codes(void)
{
    static const char* const good[] = {
        "HK4M7TRW", "hk4m-7trw", "HK4M - 7TRW", "  hk4m 7trw\n", "HK4M\t7TRW", "HK4M/7TRW",
        "ngspades://HK4M-7TRW", "NGSPADES://hk4m-7trw/", "ngSpades://HK4M7TRW/", "\tngspades://HK4M-7TRW/ \r\n",
    };
    char code[16];
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        CHECK(p2p_code_norm(good[i], code, sizeof code) == 1);
        CHECK_STR(code, "HK4M7TRW");
        CHECK(p2p_code_loose(good[i], code, sizeof code) == 1);
#ifndef NGNET_NO_WEBRTC
        /* the same as Atyha's own reader, which keeps a '/' (ours drops it: a browser may add one to a link) */
        const char* scheme = strstr(good[i], "://");
        if (strchr(scheme != NULL ? scheme + 3 : good[i], '/') == NULL) {
            char theirs[ATYHA_CODE_LEN + 1];
            CHECK(atyha_code_parse(good[i], theirs) == 1);
            CHECK_STR(theirs, "HK4M7TRW");
        }
#endif
    }
    static const char* const bad[] = {
        "",          "HK4M-7TR",   "HK4M-7TRWX", "HK4M-7TRO", "HK4G-7TRW", "HK4S-7TRW", "HK41-7TRW", "HK42-7TRW",
        "HK46-7TRW", "HK48-7TRW",  "HK40-7TRW",  "HKIM-7TRW", "HKLM-7TRW", "HKQM-7TRW", "AB2-345",   "ABC-DEF",
        "HK4M_7TRW", "HK4M.7TRW",  "ngspades:/HK4M7TRW", "http://HK4M7TRW", "ngspades://", "HK4M-7TRW-HK4M",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        strcpy(code, "junk");
        CHECK(p2p_code_norm(bad[i], code, sizeof code) == 0);
        CHECK_STR(code, ""); /* "" in out when it is not one */
#ifndef NGNET_NO_WEBRTC
        char theirs[ATYHA_CODE_LEN + 1];
        if (strncmp(bad[i], "http://", 7) != 0 && strncmp(bad[i], "ngspades:/H", 11) != 0) {
            CHECK(atyha_code_parse(bad[i], theirs) == 0);
        }
#endif
    }
    CHECK(p2p_code_norm(NULL, code, sizeof code) == 0);
    CHECK(p2p_code_norm("HK4M7TRW", code, 8) == 0); /* no room for the NUL */
    char shown[16];
    p2p_code_display("HK4M7TRW", shown, sizeof shown);
    CHECK_STR(shown, "HK4M - 7TRW");
    p2p_code_display("HK4M7TR", shown, sizeof shown);
    CHECK_STR(shown, "");
    /* fresh codes: eight symbols of the alphabet, each one read back as itself */
    char first[16];
    int  differ = 0;
    snprintf(first, sizeof first, "%s", p2p_code_generate());
    for (int i = 0; i < 200; i++) {
        const char* g = p2p_code_generate();
        CHECK(strlen(g) == 8);
        CHECK(strspn(g, "ABCDEFHJKMNPRTUVWXYZ34579") == 8);
        CHECK(p2p_code_norm(g, code, sizeof code) == 1 && !strcmp(code, g));
        differ |= strcmp(g, first) != 0;
    }
    CHECK(differ);
}

int main(void)
{
    test_set();
    test_json();
    test_classic();
    test_sign_memory();
    test_sign();
    test_list();
    test_codes();
    DONE();
}
