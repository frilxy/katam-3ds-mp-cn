#include "netaddr.h"
#include <stdio.h>
#include <string.h>

// 1..max_digits digits, no leading zero ("010" is octal to some programs), at most max.
static bool number(const char **p, int max_digits, uint32_t max, uint32_t *out) {
    const char *s = *p;
    uint32_t v = 0;
    int n = 0;
    while (*s >= '0' && *s <= '9') {
        if (++n > max_digits) return false;
        v = v * 10 + (uint32_t)(*s++ - '0');
    }
    if (n == 0 || (n > 1 && **p == '0') || v > max) return false;
    *p = s;
    *out = v;
    return true;
}

bool netaddr_parse(const char *text, NetAddr *out, const char **why) {
    NetAddr a = {.port = NETADDR_DEFAULT_PORT};
    uint32_t v;
    const char *p = text;
    while (*p == ' ') p++;
    *why = "Type the address like 203.0.113.5, or 203.0.113.5:27885 if the host gave you a port.";
    for (int i = 0; i < 4; i++) {
        if (i && *p++ != '.') return false;
        if (!number(&p, 3, 255, &v)) return false;
        a.ip[i] = (uint8_t)v;
    }
    if (*p == ':') {
        p++;
        if (!number(&p, 5, 65535, &v) || v == 0) {
            *why = "The port after the colon must be a number from 1 to 65535.";
            return false;
        }
        a.port = (uint16_t)v;
    }
    while (*p == ' ') p++;
    if (*p) return false;
    if (a.ip[0] == 0 || a.ip[0] >= 224) {
        *why = "That address cannot belong to a server. Check it with the host.";
        return false;
    }
    *out = a;
    *why = "";
    return true;
}

void netaddr_format(const NetAddr *a, char out[NETADDR_TEXT_MAX]) {
    int n = snprintf(out, NETADDR_TEXT_MAX, "%u.%u.%u.%u", a->ip[0], a->ip[1], a->ip[2], a->ip[3]);
    if (a->port != NETADDR_DEFAULT_PORT) snprintf(out + n, NETADDR_TEXT_MAX - (size_t)n, ":%u", a->port);
}
