/* kn_udp_keep() with real sockets on this computer: a socket that no longer works is replaced,
 * a good one never is. */
#define _DEFAULT_SOURCE     /* usleep on Linux */
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../udp.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static int server;
static struct sockaddr_in last;     /* who sent the last packet */

static int heard(void)              /* packets that reached the server */
{
    char b[16];
    socklen_t n = sizeof last;
    int count = 0;
    for (int i = 0; i < 20; i++, usleep(500))
        while (recvfrom(server, b, sizeof b, MSG_DONTWAIT, (struct sockaddr *)&last, &n) > 0) count++;
    return count;
}

int main(void)
{
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t n = sizeof me;
    server = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(!bind(server, (struct sockaddr *)&me, sizeof me) && !getsockname(server, (struct sockaddr *)&me, &n));

    kn_udp u;
    uint8_t b[16];
    CHECK(kn_udp_open(&u, "127.0.0.1", ntohs(me.sin_port)) == 0);
    kn_udp_send(&u, (const uint8_t *)"a", 1);
    CHECK(heard() == 1);
    uint16_t first = last.sin_port;

    /* A good link is left alone, however long it lasts. */
    for (uint32_t t = 0; t < 600000; t += 16) CHECK(!kn_udp_keep(&u, t % 1900, t) && !u.renewed);

    /* Dead for good: the system takes nothing and says so, or takes nothing and says nothing. */
    int dead = open("/dev/null", O_RDWR), old = u.fd;
    CHECK(dup2(dead, u.fd) == u.fd);
    kn_udp_send(&u, (const uint8_t *)"b", 1);
    CHECK(heard() == 0 && u.send_errors == 1 && kn_udp_recv(&u, b, sizeof b) == 0);
    int tries = 0;
    for (uint32_t silent = 0; silent < 12000; silent += 16) tries += kn_udp_keep(&u, silent, 0xFFFFF000u + silent);
    CHECK(tries == 4 && u.renewed == 4);        /* at 2, 4.5, 7 and 9.5 s, also while the clock wraps */
    kn_udp_send(&u, (const uint8_t *)"c", 1);
    CHECK(heard() == 1 && last.sin_port != first);
    CHECK(sendto(server, "d", 1, 0, (struct sockaddr *)&last, sizeof last) == 1);
    usleep(2000);
    CHECK(kn_udp_recv(&u, b, sizeof b) == 1 && b[0] == 'd');

    CHECK(u.old == -1);                         /* the new one works, so the old one is closed */

    /* Only late: what comes to the one that last worked still counts, after any number of new
     * ones. It is given up once a new one has received something. */
    struct sockaddr_in before = last;
    for (int i = 0; i < 4; i++) CHECK(kn_udp_keep(&u, 5000, 20000 + 2500 * (uint32_t)i));
    CHECK(sendto(server, "e", 1, 0, (struct sockaddr *)&before, sizeof before) == 1);
    CHECK(sendto(server, "f", 1, 0, (struct sockaddr *)&before, sizeof before) == 1);
    usleep(2000);
    CHECK(kn_udp_recv(&u, b, sizeof b) == 1 && b[0] == 'e' && u.old >= 0);
    kn_udp_send(&u, (const uint8_t *)"g", 1);
    CHECK(heard() == 1 && last.sin_port != before.sin_port);
    CHECK(sendto(server, "h", 1, 0, (struct sockaddr *)&last, sizeof last) == 1);
    usleep(2000);
    CHECK(kn_udp_recv(&u, b, sizeof b) == 1 && b[0] == 'f');
    CHECK(kn_udp_recv(&u, b, sizeof b) == 1 && b[0] == 'h' && u.old == -1);
    CHECK(kn_udp_recv(&u, b, sizeof b) == 0);

    /* Two at most: nothing piles up over a long time without Wi-Fi. */
    for (uint32_t t = 40000; t < 4000000; t += 2500) kn_udp_keep(&u, 5000, t);
    CHECK(u.renewed > 1500 && u.fd < old + 8 && u.old < old + 8);

    /* No new one to be had: the old one stays in use, and it is tried again. */
    struct rlimit was, none;
    CHECK(!getrlimit(RLIMIT_NOFILE, &was));
    none = was;
    none.rlim_cur = 0;
    CHECK(!setrlimit(RLIMIT_NOFILE, &none));
    uint32_t count = u.renewed;
    old = u.fd;
    CHECK(!kn_udp_keep(&u, 5000, 5000000) && u.fd == old && u.renewed == count);
    CHECK(!setrlimit(RLIMIT_NOFILE, &was));
    CHECK(kn_udp_keep(&u, 5000, 5000016));

    kn_udp_close(&u);
    CHECK(!kn_udp_keep(&u, 5000, 9000000) && u.fd == -1 && u.old == -1);
    puts("test_udp: ok");
    return 0;
}
