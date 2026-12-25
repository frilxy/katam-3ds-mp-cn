/* CRC-32 (zlib), SHA-256 (FIPS 180-4), HMAC (RFC 2104), PBKDF2 (RFC 8018). Checked against Python's
 * hashlib and zlib in the tests. */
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

void pbkdf2_sha256(const char *pw, const void *salt, size_t salt_len, uint32_t rounds, uint8_t out[32])
{
    static const uint8_t one[4] = { 0, 0, 0, 1 };
    struct hmac base, h;
    uint8_t u[32];
    hmac_init(&base, pw, strlen(pw));
    h = base;
    hmac_add(&h, salt, salt_len);
    hmac_add(&h, one, 4);
    hmac_end(&h, u);
    memcpy(out, u, 32);
    while (--rounds) {
        h = base;
        hmac_add(&h, u, 32);
        hmac_end(&h, u);
        for (int i = 0; i < 32; i++) out[i] ^= u[i];
    }
}

int same_bytes(const void *a, const void *b, size_t len)
{
    const uint8_t *x = a, *y = b;
    uint8_t d = 0;
    while (len--) d |= *x++ ^ *y++;
    return d == 0;
}
