/* SPDX-License-Identifier: MIT */
/* The public headers from C++: every function they declare has C linkage, so a C++ program (a game client, say)
   links against libngnet. A header without its extern "C" guard compiles here and then fails to link. */
#include <cstdio>
#include <cstring>

#include "ngnet/conn.h"
#include "ngnet/host.h"
#include "ngnet/masterlist.h"
#include "ngnet/ngnet.h"
#include "ngnet/p2p.h"
#include "ngnet/transport.h"

static int lines;

static void on_log(int level, const char* line)
{
    (void) level;
    (void) line;
    lines++;
}

static void on_event(const char* name, const char* fields)
{
    (void) name;
    (void) fields;
}

int main()
{
    int failures = 0;
    /* host.h */
    ngnet_set_log(on_log);
    ngnet_set_event(on_event);
    ngnet_info("c++ %d", 1);
    if (lines != 1) {
        std::fprintf(stderr, "the log hook was not called\n");
        failures++;
    }
    ngnet_set_log(nullptr);
    ngnet_set_event(nullptr);
    /* p2p.h */
    char code[16];
    if (!p2p_code_norm("hk4m-7trw", code, sizeof code) || std::strcmp(code, "HK4M7TRW") != 0) {
        std::fprintf(stderr, "p2p_code_norm: \"%s\"\n", code);
        failures++;
    }
    char shown[16];
    p2p_code_display("HK4M7TRW", shown, sizeof shown);
    if (std::strcmp(shown, "HK4M - 7TRW") != 0) {
        std::fprintf(stderr, "p2p_code_display: \"%s\"\n", shown);
        failures++;
    }
    /* ngnet.h: always was guarded */
    if (ngnet_set("no_such_key", "1") != -1) {
        std::fprintf(stderr, "ngnet_set accepted an unknown key\n");
        failures++;
    }
    if (failures) {
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
