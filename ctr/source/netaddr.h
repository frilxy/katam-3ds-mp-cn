#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NETADDR_DEFAULT_PORT 27885
#define NETADDR_TEXT_MAX 22 // "255.255.255.255:65535" and the terminator

typedef struct {
    uint8_t ip[4];
    uint16_t port;
} NetAddr;

// Accepts a.b.c.d or a.b.c.d:port, with spaces around it. On failure *why is a
// readable sentence and *out is unchanged.
bool netaddr_parse(const char *text, NetAddr *out, const char **why);
// The port is left out when it is the default.
void netaddr_format(const NetAddr *a, char out[NETADDR_TEXT_MAX]);
