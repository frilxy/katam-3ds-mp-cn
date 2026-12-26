#include "romread.h"
#include "sha1.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TRIES 5
#define ROM_CODE_AT 0xAC

void rom_close(RomRead *r) {
    if (r->fd >= 0) close(r->fd);
    r->fd = -1;
}

RomStatus rom_open(const char *path, RomRead *r) {
    struct stat st;
    RomStatus why = ROM_OK;
    r->fd = open(path, O_RDONLY);
    if (r->fd < 0) return errno == ENOENT ? ROM_MISSING : ROM_UNREADABLE;
    if (fstat(r->fd, &st) != 0 || !S_ISREG(st.st_mode)) why = ROM_UNREADABLE;
    else if (st.st_size < 0x100 || st.st_size > (off_t)ROM_SIZE_MAX) why = ROM_UNKNOWN;
    else r->size = (size_t)st.st_size;
    if (why != ROM_OK) rom_close(r);
    return why;
}

static bool on(const bool *flag) { return __atomic_load_n(flag, __ATOMIC_ACQUIRE); }
static void set(bool *flag) { __atomic_store_n(flag, true, __ATOMIC_RELEASE); }
static uint32_t since_start(const RomRead *r) { return (uint32_t)(r->clock_us() - r->start_us); }

// False: cancelled, or the file cannot be read.
static bool read_range(RomRead *r, size_t at, size_t end) {
    int tries = 0;
    while (at < end) {
        if (on(&r->cancelled)) return false;
        if (on(&r->paused)) {
            r->nap(20);
            continue;
        }
        size_t want = end - at < ROM_PIECE ? end - at : ROM_PIECE;
        uint64_t start = r->clock_us();
        ssize_t got = lseek(r->fd, (off_t)at, SEEK_SET) == (off_t)at ? (r->read ? r->read : read)(r->fd, r->to + at, want) : -1;
        r->read_us += (uint32_t)(r->clock_us() - start);
        if (got == 0) return false; // shorter than its size says
        if (got < 0) { // sleep mode can break a read off
            if (++tries >= TRIES) return false;
            r->retries++;
            r->nap(100);
            continue;
        }
        tries = 0;
        at += (size_t)got;
        if (r->slow_ms) r->nap((unsigned)(((uint64_t)r->slow_ms * (size_t)got + ROM_PIECE - 1) / ROM_PIECE));
    }
    return true;
}

static bool part_is_right(const RomRead *r, const RomPart *p) {
    Sha1 sha;
    uint8_t is[20];
    sha1_init(&sha);
    for (int i = 0; i < p->count; i++) sha1_update(&sha, r->to + p->range[i].at, p->range[i].size);
    sha1_final(&sha, is);
    return memcmp(is, p->sha1, sizeof is) == 0;
}

// Size and code are enough to know that this file is of no use.
static bool hopeless(const RomRead *r, const RomPlan *plan) {
    static const uint8_t none[20];
    const RomInfo *info;
    RomStatus st = rom_identify((uint32_t)r->size, none, r->to + ROM_CODE_AT, &info);
    return st == ROM_UNKNOWN || (st == ROM_WRONG_SIZE && !plan);
}

static bool read_all(RomRead *r) {
    const RomPlan *plan = r->plan && r->plan->rom_size == r->size ? r->plan : NULL;
    int next[ROM_PARTS] = {0};
    if (!plan) set(&r->other);
    if (!plan && !read_range(r, 0, ROM_CODE_AT + 4)) return false;
    for (int p = 0; plan && p < ROM_PARTS; p++) {
        const RomPart *part = &plan->part[p];
        for (int i = 0; i < part->count; i++)
            if (!read_range(r, part->range[i].at, part->range[i].at + part->range[i].size)) return false;
        if (p == 0 && hopeless(r, plan)) break;
        if (!on(&r->other) && !part_is_right(r, part)) set(&r->other);
        if (on(&r->other)) continue;
        r->part_us[p] = since_start(r);
        __atomic_store_n(&r->stage, ROM_AT_ART + p, __ATOMIC_RELEASE);
    }
    if (hopeless(r, plan)) {
        set(&r->other);
        return true;
    }
    // The rest, upwards, around what is there already.
    for (size_t at = plan ? 0 : ROM_CODE_AT + 4; at < r->size;) {
        size_t end = r->size;
        int in = -1;
        for (int p = 0; plan && p < ROM_PARTS; p++) {
            const RomPart *part = &plan->part[p];
            if (next[p] < part->count && part->range[next[p]].at < end) end = part->range[next[p]].at, in = p;
        }
        while (at < end) { // in pieces, for the other thread
            size_t stop = end - at < ROM_PIECE ? end : at + ROM_PIECE;
            if (!read_range(r, at, stop)) return false;
            at = stop;
            __atomic_store_n(&r->front, at, __ATOMIC_RELEASE);
        }
        if (in >= 0) {
            at = end + plan->part[in].range[next[in]++].size;
            __atomic_store_n(&r->front, at, __ATOMIC_RELEASE);
        }
    }
    r->all_us = since_start(r);
    return true;
}

void rom_read(RomRead *r) {
    r->start_us = r->clock_us();
    bool complete = read_all(r);
    rom_close(r);
    if (!complete) set(&r->other);
    r->status = complete ? ROM_OK : ROM_UNREADABLE; // rom_hash() says more
    set(&r->over);
}

void rom_hash(RomRead *r) {
    enum { STEP = 64 * 1024 };
    Sha1 sha;
    size_t at = 0;
    sha1_init(&sha);
    for (;;) {
        bool over = on(&r->over);
        size_t front = __atomic_load_n(&r->front, __ATOMIC_ACQUIRE);
        if (on(&r->cancelled) && over) break;
        if (on(&r->paused) || on(&r->cancelled)) {
            r->nap(20);
        } else if (at < front) {
            size_t n = front - at < STEP ? front - at : STEP;
            uint64_t start = r->clock_us();
            sha1_update(&sha, r->to + at, n);
            r->hash_us += (uint32_t)(r->clock_us() - start);
            at += n;
        } else if (over) {
            break;
        } else {
            r->nap(1);
        }
    }
    r->info = NULL;
    if (on(&r->cancelled)) r->status = ROM_UNREADABLE;
    if (r->status != ROM_OK) return;
    if (at == r->size) sha1_final(&sha, r->sha1);
    r->status = rom_identify((uint32_t)r->size, r->sha1, r->to + ROM_CODE_AT, &r->info);
    r->checked_us = since_start(r);
}
