/* Thin non-blocking UDP socket for macOS and the 3DS. On the 3DS the app must
 * have called socInit() first. */
#ifndef KN_UDP_H
#define KN_UDP_H

#include "transport.h"

typedef struct {
    int fd;                 /* -1 when closed */
    int old;                /* the one before it, still read until fd has received something, or -1 */
    uint32_t ip;            /* server, host byte order */
    uint16_t port;
    uint32_t send_errors, recv_errors;      /* packets the system did not take, failed reads; for the log */
    uint32_t renewed, renewed_at;           /* how often, and when last: see kn_udp_keep() */
} kn_udp;

/* Strict dotted IPv4, "a.b.c.d". Returns 0 or -1. */
int kn_parse_ipv4(const char *text, uint32_t *ip);

/* Returns 0, or -1 for a bad address or a socket error. */
int kn_udp_open(kn_udp *u, const char *ip, uint16_t port);

/* Best effort: a full buffer or a network error counts as packet loss.
 * Matches kn_client_config.send, with the kn_udp as send_user. */
void kn_udp_send(void *u, const uint8_t *data, size_t len);

/* Next datagram from the server, others are discarded. 0 = nothing waiting. */
size_t kn_udp_recv(kn_udp *u, uint8_t *buf, size_t cap);

/* After a real loss of the Wi-Fi a socket may never work again, and nobody says so. So call this
 * every frame of a session, after reading: with nothing heard for 2 s it opens a new socket, and
 * again every 2.5 s until something arrives. The server follows to the new port. The last one that
 * worked is read as well until a new one has received something: what is only late still comes
 * there. So two are open at most. If no new one can be had, all stays. Never waits. Returns 1 for
 * a new one. */
int kn_udp_keep(kn_udp *u, uint32_t silent_ms, uint32_t now_ms);

void kn_udp_close(kn_udp *u);

/* The same three functions as a transport. *u must stay where it is. */
kn_transport kn_udp_transport(kn_udp *u);

#endif
