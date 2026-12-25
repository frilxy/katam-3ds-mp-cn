#include "romread.h"
#include "sha1.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define TRIES 5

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

void rom_read(RomRead *r) {
    Sha1 sha;
    size_t at = 0;
    int tries = 0;
    r->status = ROM_UNREADABLE;
    r->info = NULL;
    r->read_us = r->hash_us = r->retries = 0;
    sha1_init(&sha);
    while (at < r->size && !on(&r->cancelled)) {
        if (on(&r->paused)) {
            r->nap(20);
            continue;
        }
        size_t want = r->size - at < ROM_PIECE ? r->size - at : ROM_PIECE;
        uint64_t start = r->clock_us();
        ssize_t got = read(r->fd, r->to + at, want);
        uint64_t mid = r->clock_us();
        r->read_us += (uint32_t)(mid - start);
        if (got == 0) break; // shorter than its size says
        if (got < 0) { // sleep mode can break a read off
            if (++tries >= TRIES || lseek(r->fd, (off_t)at, SEEK_SET) != (off_t)at) break;
            r->retries++;
            r->nap(100);
            continue;
        }
        tries = 0;
        sha1_update(&sha, r->to + at, (size_t)got);
        r->hash_us += (uint32_t)(r->clock_us() - mid);
        at += (size_t)got;
        if (r->slow_ms) r->nap(r->slow_ms);
    }
    rom_close(r);
    if (at != r->size) return;
    sha1_final(&sha, r->sha1);
    r->status = rom_identify((uint32_t)r->size, r->sha1, r->to + 0xAC, &r->info);
}
