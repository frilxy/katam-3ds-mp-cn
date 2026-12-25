// Reads the ROM file and checks it on the same pass. No 3DS header is needed.
#pragma once
#include "roms.h"

typedef struct {
    // Set before the start.
    int fd; // closed by rom_read()
    uint8_t *to;
    size_t size;                       // from rom_open()
    uint64_t (*clock_us)(void);
    void (*nap)(unsigned ms);          // waits; used while paused and before trying again
    unsigned slow_ms;                  // tests: extra time per piece
    // May be set by another thread at any time (atomic).
    bool paused, cancelled;
    // The result, valid when rom_read() has returned.
    RomStatus status;
    const RomInfo *info; // the matching row, or NULL
    uint8_t sha1[20];
    uint32_t read_us, hash_us, retries;
} RomRead;

#define ROM_PIECE (1u << 20)

// Opens the file and looks at its size. Takes no time. ROM_OK: r->fd and r->size are set.
RomStatus rom_open(const char *path, RomRead *r);
void rom_read(RomRead *r); // the slow part
void rom_close(RomRead *r); // only if rom_read() is not called after all
