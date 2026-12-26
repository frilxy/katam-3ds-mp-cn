/* CRC-32 (zlib), SHA-256 (FIPS 180-4), HMAC (RFC 2104), checked against Python's hashlib and zlib in the
 * tests. X25519 (RFC 7748), checked against the vectors of the RFC. */
#include <string.h>
#include "diag_int.h"

uint32_t diag_crc32(uint32_t crc, const void *data, size_t len)
{
    static uint32_t table[256];
    static uint32_t ready;
    const uint8_t *p = data;
    if (!ALOAD(&ready)) {       /* two threads may fill it at once: with the same values */
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            RSTORE(&table[i], c);
        }
        ASTORE(&ready, 1);
    }
    crc = ~crc;
    while (len--) crc = RLOAD(&table[(crc ^ *p++) & 255]) ^ crc >> 8;
    return ~crc;
}

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void compress(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++, p += 4)
        w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3)
            + (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t e = v[4], a = v[0];
        uint32_t t1 = v[7] + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 28);
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

void sha256_init(struct sha256 *s)
{
    static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, iv, sizeof iv);
    s->len = 0;
}

void sha256_add(struct sha256 *s, const void *data, size_t len)
{
    const uint8_t *p = data;
    size_t have = s->len & 63;
    s->len += len;
    if (have) {
        size_t n = 64 - have < len ? 64 - have : len;
        memcpy(s->buf + have, p, n);
        p += n; len -= n;
        if (have + n < 64) return;
        compress(s->h, s->buf);
    }
    for (; len >= 64; p += 64, len -= 64) compress(s->h, p);
    memcpy(s->buf, p, len);
}

void sha256_end(struct sha256 *s, uint8_t out[32])
{
    static const uint8_t pad[64] = { 0x80 };
    uint64_t bits = s->len * 8;
    uint8_t n[8];
    for (int i = 0; i < 8; i++) n[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_add(s, pad, 1 + ((55 - s->len) & 63));
    sha256_add(s, n, 8);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i & 3)));
}

void hmac_init(struct hmac *h, const void *key, size_t len)
{
    uint8_t k[64] = { 0 }, x[64];
    if (len > 64) {
        struct sha256 s;
        sha256_init(&s); sha256_add(&s, key, len); sha256_end(&s, k);
    } else memcpy(k, key, len);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x36;
    sha256_init(&h->in); sha256_add(&h->in, x, 64);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x5c;
    sha256_init(&h->out); sha256_add(&h->out, x, 64);
}

void hmac_add(struct hmac *h, const void *data, size_t len) { sha256_add(&h->in, data, len); }

void hmac_end(struct hmac *h, uint8_t out[32])
{
    uint8_t d[32];
    sha256_end(&h->in, d);
    sha256_add(&h->out, d, 32);
    sha256_end(&h->out, out);
}

int same_bytes(const void *a, const void *b, size_t len)
{
    const uint8_t *x = a, *y = b;
    uint8_t d = 0;
    while (len--) d |= *x++ ^ *y++;
    return d == 0;
}

/* ---- X25519. Numbers modulo 2^255 - 19 are eight 32-bit words below 2^256, which is 38 modulo the prime.
 * No branch and no address depends on a secret. */

typedef uint32_t fe[8];

static void fe_fold(fe r, uint32_t carry)       /* adds carry * 2^256 */
{
    for (int k = 0; k < 2; k++) {
        uint64_t t = (uint64_t)carry * 38;
        for (int i = 0; i < 8; i++) { t += r[i]; r[i] = (uint32_t)t; t >>= 32; }
        carry = (uint32_t)t;
    }
}

static void fe_add(fe r, const fe a, const fe b)
{
    uint64_t t = 0;
    for (int i = 0; i < 8; i++) { t += (uint64_t)a[i] + b[i]; r[i] = (uint32_t)t; t >>= 32; }
    fe_fold(r, (uint32_t)t);
}

static void fe_sub(fe r, const fe a, const fe b)
{
    uint32_t borrow = 0;
    for (int i = 0; i < 8; i++) {
        uint64_t t = (uint64_t)a[i] - b[i] - borrow;
        r[i] = (uint32_t)t;
        borrow = (uint32_t)(t >> 32) & 1;
    }
    for (int k = 0; k < 2; k++) {
        uint32_t less = borrow * 38;
        for (int i = 0; i < 8; i++) {
            uint64_t t = (uint64_t)r[i] - less;
            r[i] = (uint32_t)t;
            less = (uint32_t)(t >> 32) & 1;
        }
        borrow = less;
    }
}

static void fe_mul(fe r, const fe a, const fe b)
{
    uint32_t w[16] = { 0 };
    uint64_t t;
    for (int i = 0; i < 8; i++) {
        t = 0;
        for (int j = 0; j < 8; j++) { t += (uint64_t)a[i] * b[j] + w[i + j]; w[i + j] = (uint32_t)t; t >>= 32; }
        w[i + 8] = (uint32_t)t;
    }
    t = 0;
    for (int i = 0; i < 8; i++) { t += (uint64_t)w[i + 8] * 38 + w[i]; r[i] = (uint32_t)t; t >>= 32; }
    fe_fold(r, (uint32_t)t);
}

static void fe_swap(fe a, fe b, uint32_t yes)
{
    uint32_t mask = 0u - yes;
    for (int i = 0; i < 8; i++) { uint32_t t = (a[i] ^ b[i]) & mask; a[i] ^= t; b[i] ^= t; }
}

static void fe_invert(fe r, const fe a)         /* a^(p - 2); p - 2 has all of its 255 bits set but 2 and 4 */
{
    fe t;
    memcpy(t, a, sizeof t);
    for (int i = 253; i >= 0; i--) {
        fe_mul(t, t, t);
        if (i != 2 && i != 4) fe_mul(t, t, a);
    }
    memcpy(r, t, sizeof t);
}

static void fe_out(uint8_t o[32], fe a)         /* the one value below the prime */
{
    fe s;
    uint64_t t = (uint64_t)(a[7] >> 31) * 19;
    a[7] &= 0x7FFFFFFF;
    for (int i = 0; i < 8; i++) { t += a[i]; a[i] = (uint32_t)t; t >>= 32; }
    t = 19;
    for (int i = 0; i < 8; i++) { t += a[i]; s[i] = (uint32_t)t; t >>= 32; }
    fe_swap(a, s, s[7] >> 31);
    a[7] &= 0x7FFFFFFF;
    for (int i = 0; i < 32; i++) o[i] = (uint8_t)(a[i / 4] >> (8 * (i & 3)));
}

int x25519(uint8_t out[32], const uint8_t secret[32], const uint8_t point[32])
{
    static const fe a24 = { 121665 };
    static const uint8_t zero[32];
    fe x1 = { 0 }, x2 = { 1 }, z2 = { 0 }, x3, z3 = { 1 }, a, b, c, d, e;
    uint8_t k[32];
    uint32_t swap = 0;
    memcpy(k, secret, 32);
    k[0] &= 248;
    k[31] = (uint8_t)((k[31] & 127) | 64);
    for (int i = 0; i < 32; i++) x1[i / 4] |= (uint32_t)point[i] << (8 * (i & 3));
    x1[7] &= 0x7FFFFFFF;
    memcpy(x3, x1, sizeof x3);
    for (int i = 254; i >= 0; i--) {
        uint32_t bit = k[i / 8] >> (i & 7) & 1;
        fe_swap(x2, x3, swap ^ bit);
        fe_swap(z2, z3, swap ^ bit);
        swap = bit;
        fe_add(a, x2, z2);
        fe_sub(b, x2, z2);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(d, d, a);                /* DA */
        fe_mul(c, c, b);                /* CB */
        fe_mul(a, a, a);                /* AA */
        fe_mul(b, b, b);                /* BB */
        fe_sub(e, a, b);                /* E */
        fe_mul(x2, a, b);
        fe_mul(z2, e, a24);
        fe_add(z2, z2, a);
        fe_mul(z2, z2, e);
        fe_add(x3, d, c);
        fe_mul(x3, x3, x3);
        fe_sub(z3, d, c);
        fe_mul(z3, z3, z3);
        fe_mul(z3, z3, x1);
    }
    fe_swap(x2, x3, swap);
    fe_swap(z2, z3, swap);
    fe_invert(z2, z2);
    fe_mul(x2, x2, z2);
    fe_out(out, x2);
    memset(k, 0, sizeof k);
    return same_bytes(out, zero, 32) ? -1 : 0;
}
