#include "sha1.h"
#include <string.h>

static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }

static void do_block(uint32_t h[5], const uint8_t *p) {
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k, x;
        if (i < 16) {
            memcpy(&x, p + i * 4, 4);
            x = __builtin_bswap32(x);
        } else {
            x = rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
        }
        w[i & 15] = x;
        if (i < 20) f = d ^ (b & (c ^ d)), k = 0x5A827999;
        else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
        else if (i < 60) f = (b & c) | (d & (b | c)), k = 0x8F1BBCDC;
        else f = b ^ c ^ d, k = 0xCA62C1D6;
        uint32_t t = rol(a, 5) + f + e + k + x;
        e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

void sha1_init(Sha1 *s) {
    static const uint32_t start[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    memset(s, 0, sizeof *s);
    memcpy(s->h, start, sizeof start);
}

void sha1_update(Sha1 *s, const void *data, size_t len) {
    const uint8_t *p = data;
    size_t have = s->bytes & 63;
    if (!len) return;
    s->bytes += len;
    if (have) {
        size_t take = 64 - have < len ? 64 - have : len;
        memcpy(s->block + have, p, take);
        p += take, len -= take;
        if (have + take < 64) return;
        do_block(s->h, s->block);
    }
    for (; len >= 64; p += 64, len -= 64) do_block(s->h, p);
    if (len) memcpy(s->block, p, len);
}

void sha1_final(Sha1 *s, uint8_t out[20]) {
    uint64_t bits = s->bytes * 8;
    uint8_t pad[72] = {0x80};
    size_t n = 64 - ((s->bytes + 8) & 63);
    for (int i = 0; i < 8; i++) pad[n + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(s, pad, n + 8);
    for (int i = 0; i < 20; i++) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
