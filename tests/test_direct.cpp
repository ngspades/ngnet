/* SPDX-License-Identifier: MIT */
/* WebRTC direct: a "browser" (libdatachannel's C++ API in this process, doing what web/ngnet_web.js's
   ngnet_rtc_direct does) joins a ngnet server from its row alone (address, webrtc_port, dtls_fingerprint): its
   offer's ICE username and password are one string R, the server's answer is built here (ICE-lite, R, one host
   candidate, setup:passive, the server's fingerprint) and nothing is signalled. The server makes the peer at the
   browser's first STUN request (rtcw_direct_listen), the offer callback sees its address there. Checks the join,
   both channels both ways, a refusal (the request goes unanswered), and a wrong fingerprint (DTLS fails). */
#include <rtc/rtc.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include "check.h"
extern "C" {
#include "internal.h"
}

static int         connects, refuse, offers;
static std::string offer_ip;
static uint32_t    connect_data;
static conn_t*     last;
static std::string got_server;
static int         got_channel = -1;

static int on_offer(void*, const char* ip, const char** why)
{
    offers++;
    offer_ip = ip;
    if (refuse) {
        *why = "banned";
        return 1;
    }
    return 0;
}
static void on_connect(void*, conn_t* c, uint32_t d)
{
    connects++;
    connect_data = d;
    last         = c;
}
static void on_receive(void*, conn_t*, uint8_t ch, const uint8_t* d, size_t n)
{
    got_channel = ch;
    got_server.assign((const char*) d, n);
}
static void on_closed(void*, conn_t*) {}

struct Browser
{
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel>    dc[2];
    std::mutex                           mu;
    std::atomic<int>                     opens{0};
    std::atomic<bool>                    failed{false};
    std::vector<std::string>             got;
};

static std::string random_r()
{
    static const char  alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::random_device rd;
    std::string        r;
    for (int i = 0; i < 32; i++) {
        r += alphabet[rd() % 62];
    }
    return r;
}

/* the browser's side of ngnet_rtc_direct */
static std::unique_ptr<Browser> direct(const std::string& address, int port, const std::string& fingerprint,
                                       uint32_t data)
{
    auto              b = std::make_unique<Browser>();
    Browser*          raw = b.get();
    rtc::Configuration config;
    config.bindAddress            = "127.0.0.1";
    config.disableAutoNegotiation = true;
    b->pc                         = std::make_shared<rtc::PeerConnection>(config);
    b->pc->onStateChange([raw](rtc::PeerConnection::State s) {
        if (s == rtc::PeerConnection::State::Failed || s == rtc::PeerConnection::State::Closed) {
            raw->failed = true;
        }
    });
    b->dc[0] = b->pc->createDataChannel("reliable");
    rtc::DataChannelInit init;
    init.reliability.unordered      = true;
    init.reliability.maxRetransmits = 0;
    b->dc[1]                        = b->pc->createDataChannel("unreliable", init);
    for (int n = 0; n < 2; n++) {
        b->dc[n]->onOpen([raw, data]() {
            if (++raw->opens == 2) {
                raw->dc[0]->send("connect " + std::to_string(data));
            }
        });
        b->dc[n]->onMessage([raw](rtc::message_variant m) {
            std::lock_guard<std::mutex> lock(raw->mu);
            if (std::holds_alternative<rtc::binary>(m)) {
                auto& bin = std::get<rtc::binary>(m);
                raw->got.emplace_back((const char*) bin.data(), bin.size());
            } else {
                raw->got.push_back(std::get<std::string>(m));
            }
        });
    }
    std::string               r = random_r();
    rtc::LocalDescriptionInit cred;
    cred.iceUfrag = r;
    cred.icePwd   = r;
    b->pc->setLocalDescription(rtc::Description::Type::Offer, cred);
    std::string mid = "0";
    auto        local = b->pc->localDescription();
    if (local.has_value()) {
        std::string sdp = std::string(*local);
        size_t      at  = sdp.find("a=mid:");
        if (at != std::string::npos) {
            mid = sdp.substr(at + 6, sdp.find_first_of("\r\n", at) - at - 6);
        }
    }
    std::string ip = address.find(':') != std::string::npos ? "IP6" : "IP4";
    std::string p  = std::to_string(port);
    std::string answer = "v=0\r\no=- 0 0 IN " + ip + " " + address + "\r\ns=-\r\nt=0 0\r\na=ice-lite\r\na=group:BUNDLE " +
                         mid + "\r\nm=application " + p + " UDP/DTLS/SCTP webrtc-datachannel\r\nc=IN " + ip + " " +
                         address + "\r\na=mid:" + mid + "\r\na=ice-ufrag:" + r + "\r\na=ice-pwd:" + r +
                         "\r\na=fingerprint:" + fingerprint +
                         "\r\na=setup:passive\r\na=sctp-port:5000\r\na=max-message-size:262144\r\na=candidate:1 1 UDP "
                         "2113937151 " + address + " " + p + " typ host\r\na=end-of-candidates\r\n";
    b->pc->setRemoteDescription(rtc::Description(answer, rtc::Description::Type::Answer));
    return b;
}

static void pump(int ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    do {
        ngnet_service();
        ngnet_sleep_ms(5);
    } while (ngnet_now_ns() < until);
}

int main()
{
    if (getenv("NGNET_TEST_VERBOSE") == nullptr) {
        ngnet_set_log([](int, const char*) {});
    }
    ngnet_set("master", "-");
    ngnet_set("webrtc_port", "41951");
    ngnet_set("bind", "127.0.0.1");
    ngnet_set("stun", "");
    ngnet_server_events_t ev = {nullptr, on_offer, on_connect, on_receive, on_closed, nullptr};
    CHECK(ngnet_server_start(41950, &ev) == 0);
    CHECK(ngnet_webrtc_port() == 41951);
    std::string fp = ngnet_rtc_fingerprint();
    CHECK(fp.rfind("sha-256 ", 0) == 0);

    {
        /* the row's address, port and fingerprint: joined with no signalling */
        auto b = direct("127.0.0.1", 41951, fp, 7);
        for (int i = 0; i < 200 && connects == 0; i++) {
            pump(50);
        }
        CHECK(connects == 1);
        CHECK(connect_data == 7);
        CHECK(offers == 1 && offer_ip == "127.0.0.1");
        CHECK(last != nullptr && !strcmp(last->address, "127.0.0.1"));
        if (last != nullptr) {
            b->dc[0]->send(rtc::binary{std::byte('p'), std::byte('i'), std::byte('n'), std::byte('g')});
            pump(300);
            CHECK(got_channel == 0 && got_server == "ping");
            b->dc[1]->send(rtc::binary{std::byte('f'), std::byte('a'), std::byte('s'), std::byte('t')});
            pump(300);
            CHECK(got_channel == 1 && got_server == "fast");
            CHECK(conn_send(last, 0, (const uint8_t*) "pong", 4, 1) == 0);
            pump(300);
            {
                std::lock_guard<std::mutex> lock(b->mu);
                CHECK(!b->got.empty() && b->got.back() == "pong");
            }
            CHECK(ngnet_server_count() == 1);
        }
        b->pc->close();
        pump(300);
    }

    {
        /* refused by the offer callback: no peer is made, the browser hears nothing */
        refuse    = 1;
        offers    = 0;
        auto b    = direct("127.0.0.1", 41951, fp, 8);
        pump(3000);
        CHECK(offers >= 1);
        CHECK(connects == 1);
        CHECK(b->opens == 0);
        b->pc->close();
        refuse = 0;
    }

    {
        /* a wrong fingerprint: the browser's DTLS refuses the server */
        std::string wrong = "sha-256 ";
        for (int i = 0; i < 32; i++) {
            wrong += i ? ":AB" : "AB";
        }
        auto b = direct("127.0.0.1", 41951, wrong, 9);
        for (int i = 0; i < 200 && !b->failed; i++) {
            pump(50);
        }
        CHECK(b->failed);
        CHECK(connects == 1);
        b->pc->close();
    }

    pump(200);
    ngnet_server_stop();
    DONE();
}
