/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Zero-config announce (the classic 0.75 master announce is sniffed) and the HELLOINFO intercept, with the program's
   plain ENet calls. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "internal.h"

#define PORT 41910

static int udp_query(const char* word, size_t pad_to, char* reply, size_t size, ENetHost* host)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to = {0};
    to.sin_family      = AF_INET;
    to.sin_port        = htons(PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    char query[1500];
    memset(query, 0, sizeof query);
    memcpy(query, word, strlen(word));
    size_t n = pad_to > strlen(word) ? pad_to : strlen(word);
    sendto(fd, query, n, 0, (struct sockaddr*) &to, sizeof to);
    ENetEvent ev;
    int got = -1;
    for (int i = 0; i < 20 && got < 0; i++) {
        enet_host_service(host, &ev, 10); /* the intercept answers inside the program's own service call */
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 0) > 0) {
            got = (int) recv(fd, reply, size - 1, 0);
        }
    }
    close(fd);
    if (got >= 0) {
        reply[got] = 0;
    }
    return got;
}

int main(void)
{
    enet_initialize();
    ngnet_set("webrtc", "1"); /* the opt-in */
    ngnet_set("master", "-");
    ngnet_set("webrtc_port", "41911");
    ngnet_set("key_file", "/tmp/ngnet-hello-test.key");
    ngnet_set("cert_file", "/tmp/ngnet-hello-test.pem");
    ENetAddress addr = {ENET_HOST_ANY, PORT};
    ENetHost*   server = enet_host_create(&addr, 8, 1, 0, 0);
    ENetHost*   master = enet_host_create(NULL, 2, 1, 0, 0); /* the 0.75 master list's own host */
    CHECK(server && master);
    ENetEvent ev;
    enet_host_service(server, &ev, 0);

    /* before any announce is seen, the defaults */
    char reply[2048];
    CHECK(udp_query("HELLOINFO", 0, reply, sizeof reply, server) > 0);
    ngj_t* j = ngj_parse(reply, strlen(reply));
    CHECK(j && !strcmp(ngj_str(j, "kind"), "info"));
    CHECK_STR(ngj_str(j, "name"), "ngnet server");
    ngj_free(j);

    /* the program announces to a classic master (here: to itself) with connect data 31 */
    ENetAddress to;
    enet_address_set_host(&to, "127.0.0.1");
    to.port = PORT;
    ENetPeer* peer = enet_host_connect(master, &to, 1, 31);
    CHECK(peer != NULL);
    int up = 0;
    for (int i = 0; i < 200 && !up; i++) {
        enet_host_service(server, &ev, 2);
        if (enet_host_service(master, &ev, 2) > 0 && ev.type == ENET_EVENT_TYPE_CONNECT) {
            up = 1;
        }
    }
    CHECK(up);
    uint8_t pkt[64] = {16, (PORT & 0xFF), (PORT >> 8)};
    size_t  n       = 3;
    memcpy(pkt + n, "Classic Server\0tdm\0pyramid\0", 27);
    n += 27;
    enet_peer_send(peer, 0, enet_packet_create(pkt, n, ENET_PACKET_FLAG_RELIABLE));
    uint8_t count = 7;
    enet_peer_send(peer, 0, enet_packet_create(&count, 1, ENET_PACKET_FLAG_RELIABLE));
    enet_host_flush(master);

    CHECK(udp_query("HELLOINFO", 0, reply, sizeof reply, server) > 0);
    j = ngj_parse(reply, strlen(reply));
    CHECK(j != NULL);
    CHECK_STR(ngj_str(j, "name"), "Classic Server");
    CHECK_STR(ngj_str(j, "game_mode"), "tdm");
    CHECK_STR(ngj_str(j, "map"), "pyramid");
    CHECK_STR(ngj_str(j, "protocol"), "0.75"); /* the default in this case */
    CHECK(ngj_num(j, "players_current", -1) == 7);
    CHECK(ngj_num(j, "players_max", -1) == 16);
    ngj_free(j);

    /* a padded query is answered too; a word that only starts like it is not */
    CHECK(udp_query("HELLOINFO", 1024, reply, sizeof reply, server) > 0);
    CHECK(udp_query("HELLOINF", 0, reply, sizeof reply, server) < 0);

    /* an explicit ngnet_set wins over the sniffed name, a count change follows */
    ngnet_set("name", "Explicit");
    count = 9;
    enet_peer_send(peer, 0, enet_packet_create(&count, 1, ENET_PACKET_FLAG_RELIABLE));
    CHECK(udp_query("HELLOINFO", 0, reply, sizeof reply, server) > 0);
    j = ngj_parse(reply, strlen(reply));
    CHECK_STR(ngj_str(j, "name"), "Explicit");
    CHECK(ngj_num(j, "players_current", -1) == 9);
    ngj_free(j);

    /* a program that installed its own intercept keeps it: the library does not answer */
    server->intercept = NULL;
    CHECK(udp_query("HELLOINFO", 0, reply, sizeof reply, server) < 0);

    enet_host_destroy(master);
    enet_host_destroy(server);
    remove("/tmp/ngnet-hello-test.key");
    remove("/tmp/ngnet-hello-test.pem");
    DONE();
}
