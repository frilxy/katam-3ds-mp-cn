#if !defined(__3DS__) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L
#endif
#include "udp.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int kn_parse_ipv4(const char *t, uint32_t *ip)
{
    uint32_t out = 0;
    for (int part = 0; part < 4; part++) {
        unsigned v = 0, digits = 0;
        while (*t >= '0' && *t <= '9' && digits < 3) {
            v = v * 10 + (unsigned)(*t++ - '0');
            digits++;
        }
        if (!digits || v > 255 || (part < 3 && *t++ != '.'))
            return -1;
        out = out << 8 | v;
    }
    if (*t)
        return -1;
    *ip = out;
    return 0;
}

int kn_udp_open(kn_udp *u, const char *ip, uint16_t port)
{
    u->fd = -1;
    u->port = port;
    if (port == 0 || kn_parse_ipv4(ip, &u->ip) != 0)
        return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return -1;
    }
    u->fd = fd;
    return 0;
}

/* sendto/recvfrom with our own source check instead of connect(): a connected
 * socket reports ICMP errors from an earlier packet, which we want to ignore. */
void kn_udp_send(void *user, const uint8_t *data, size_t len)
{
    kn_udp *u = user;
    struct sockaddr_in to;
    if (u->fd < 0)
        return;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(u->port);
    to.sin_addr.s_addr = htonl(u->ip);
    (void)sendto(u->fd, data, len, 0, (const struct sockaddr *)&to, sizeof to);
}

size_t kn_udp_recv(kn_udp *u, uint8_t *buf, size_t cap)
{
    /* The limit keeps a flood of foreign packets from holding up the frame. */
    for (int tries = 0; u->fd >= 0 && tries < 64; tries++) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        memset(&from, 0, sizeof from);
        ssize_t n = recvfrom(u->fd, buf, cap, 0, (struct sockaddr *)&from, &from_len);
        if (n < 0)
            return 0;
        if (n > 0 && ntohl(from.sin_addr.s_addr) == u->ip && ntohs(from.sin_port) == u->port)
            return (size_t)n;
    }
    return 0;
}

void kn_udp_close(kn_udp *u)
{
    if (u->fd >= 0)
        close(u->fd);
    u->fd = -1;
}

static size_t recv_any(void *self, uint8_t *buf, size_t cap) { return kn_udp_recv(self, buf, cap); }
static void close_any(void *self) { kn_udp_close(self); }

kn_transport kn_udp_transport(kn_udp *u)
{
    return (kn_transport){ kn_udp_send, recv_any, close_any, u };
}
