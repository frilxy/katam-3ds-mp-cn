#include "uds_frame.h"
#include <string.h>

bool uds_pack(UdsFrame *f, const uint8_t *packet, size_t len) {
    if (!len || len > UDS_PACKET_MAX || f->len + 2 + len > sizeof f->data) return false;
    f->data[f->len] = (uint8_t)len;
    f->data[f->len + 1] = (uint8_t)(len >> 8);
    memcpy(f->data + f->len + 2, packet, len);
    f->len += 2 + len;
    return true;
}

static size_t length_at(const UdsUnpack *u, size_t at) { return u->data[at] | (size_t)u->data[at + 1] << 8; }

bool uds_unpack_begin(UdsUnpack *u, size_t len) {
    size_t at = 0;
    u->len = u->at = 0;
    if (!len || len > sizeof u->data) return false;
    while (at < len) {
        if (len - at < 2) return false;
        size_t n = length_at(u, at);
        if (!n || n > UDS_PACKET_MAX || n > len - at - 2) return false;
        at += 2 + n;
    }
    u->len = len;
    return true;
}

size_t uds_unpack(UdsUnpack *u, uint8_t *buf, size_t cap) {
    while (u->at < u->len) {
        size_t n = length_at(u, u->at), from = u->at + 2;
        u->at = from + n;
        if (n > cap) continue;
        memcpy(buf, u->data + from, n);
        return n;
    }
    return 0;
}

// --- Beacon -------------------------------------------------------------------

static const uint8_t magic[4] = {'K', 'A', 'M', 1};
enum { AT_PROTO = 4, AT_ROM = 5, AT_BUILD = 13, AT_PLAYERS = 21, AT_STARTED = 22, AT_TAG = 23, AT_SUM = UDS_INFO_BYTES - 1 };
_Static_assert(AT_TAG + NAMETAG_MAX + 1 <= AT_SUM, "all of it fits");

static uint8_t sum(const uint8_t *p) {
    uint8_t s = 0x5A;
    for (int i = 0; i < AT_SUM; i++) s = (uint8_t)((s << 1 | s >> 7) ^ p[i]);
    return s;
}

void uds_info_write(const UdsInfo *i, uint8_t out[UDS_INFO_BYTES]) {
    memset(out, 0, UDS_INFO_BYTES);
    memcpy(out, magic, sizeof magic);
    out[AT_PROTO] = i->proto;
    memcpy(out + AT_ROM, i->rom, sizeof i->rom);
    memcpy(out + AT_BUILD, i->build, sizeof i->build);
    out[AT_PLAYERS] = i->players;
    out[AT_STARTED] = i->started;
    for (int k = 0; k < NAMETAG_MAX && i->tag[k]; k++) out[AT_TAG + k] = (uint8_t)i->tag[k];
    out[AT_SUM] = sum(out);
}

bool uds_info_read(const uint8_t *data, size_t len, UdsInfo *out) {
    const char *why;
    memset(out, 0, sizeof *out);
    if (len < UDS_INFO_BYTES || memcmp(data, magic, sizeof magic) || data[AT_SUM] != sum(data)) return false;
    out->proto = data[AT_PROTO];
    memcpy(out->rom, data + AT_ROM, sizeof out->rom);
    memcpy(out->build, data + AT_BUILD, sizeof out->build);
    out->players = data[AT_PLAYERS];
    out->started = data[AT_STARTED] != 0;
    memcpy(out->tag, data + AT_TAG, NAMETAG_MAX);
    // It goes on the screen, so it has to be one that a player could have typed.
    return data[AT_STARTED] <= 1 && out->players >= 1 && out->players <= 4 && nametag_valid(out->tag, &why);
}

// --- Mailbox ------------------------------------------------------------------

static void copy_in(UdsBox *b, uint32_t at, const uint8_t *from, size_t n) {
    for (size_t i = 0; i < n;) {
        uint32_t p = (at + (uint32_t)i) % UDS_BOX_BYTES;
        size_t k = n - i < UDS_BOX_BYTES - p ? n - i : UDS_BOX_BYTES - p;
        memcpy(b->data + p, from + i, k);
        i += k;
    }
}

static void copy_out(const UdsBox *b, uint32_t at, uint8_t *to, size_t n) {
    for (size_t i = 0; i < n;) {
        uint32_t p = (at + (uint32_t)i) % UDS_BOX_BYTES;
        size_t k = n - i < UDS_BOX_BYTES - p ? n - i : UDS_BOX_BYTES - p;
        memcpy(to + i, b->data + p, k);
        i += k;
    }
}

void uds_box_clear(UdsBox *b) {
    __atomic_store_n(&b->r, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&b->w, 0, __ATOMIC_RELEASE);
}

bool uds_box_put(UdsBox *b, const uint8_t *packet, size_t len) {
    uint32_t w = b->w, used = w - __atomic_load_n(&b->r, __ATOMIC_ACQUIRE);
    uint8_t head[2] = {(uint8_t)len, (uint8_t)(len >> 8)};
    if (!len || len > UDS_PACKET_MAX || UDS_BOX_BYTES - used < 2 + len) return false;
    copy_in(b, w, head, 2);
    copy_in(b, w + 2, packet, len);
    __atomic_store_n(&b->w, w + 2 + (uint32_t)len, __ATOMIC_RELEASE);
    return true;
}

size_t uds_box_take(UdsBox *b, uint8_t *buf, size_t cap) {
    uint32_t r = b->r;
    uint8_t head[2];
    while (__atomic_load_n(&b->w, __ATOMIC_ACQUIRE) != r) {
        copy_out(b, r, head, 2);
        size_t n = head[0] | (size_t)head[1] << 8;
        if (n <= cap) copy_out(b, r + 2, buf, n);
        r += 2 + (uint32_t)n;
        __atomic_store_n(&b->r, r, __ATOMIC_RELEASE);
        if (n <= cap) return n;
    }
    return 0;
}
