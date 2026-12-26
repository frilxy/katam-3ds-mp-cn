// Reads the ROM file and checks it at the same time. No 3DS header is needed.
//
// What the menu shows and plays first is read first (rom_ranges.c), and checked on its own, so the
// menu need not wait for the rest. Two threads: rom_read() reads, rom_hash() follows it with the
// SHA-1 of the whole file. With one thread: one after the other.
#pragma once
#include "roms.h"
#include <sys/types.h>

typedef struct {
    uint32_t at, size;
} RomRange;

typedef struct {
    const RomRange *range; // upwards, nothing twice
    int count;
    uint8_t sha1[20]; // of all of them, one after the other
} RomPart;

enum { ROM_PARTS = 2 }; // art, sound
typedef struct {
    uint32_t rom_size;
    RomPart part[ROM_PARTS]; // they have no bytes in common
} RomPlan;
extern const RomPlan rom_plan; // rom_ranges.c, for the supported ROM

typedef enum {
    ROM_AT_NOTHING,
    ROM_AT_ART,   // what the menu shows is there, and it is right
    ROM_AT_SOUND, // also what it plays
    ROM_AT_ALL,   // over, whatever the result
} RomStage;

typedef struct {
    // Set before the start.
    int fd; // closed by rom_read()
    uint8_t *to;
    size_t size;                       // from rom_open()
    const RomPlan *plan;
    uint64_t (*clock_us)(void);
    void (*nap)(unsigned ms);          // waits; used while paused and before trying again
    unsigned slow_ms;                  // tests: extra time per piece of full size
    ssize_t (*read)(int fd, void *to, size_t size); // tests: instead of read()
    // May be set by another thread at any time (atomic).
    bool paused, cancelled;
    // May be read by another thread at any time (atomic).
    RomStage stage; // up to ROM_AT_SOUND
    bool other;     // art and sound will not be reported: not the ROM they are known for
    // Between the two threads (atomic).
    size_t front; // all before it has been read
    bool over;    // nothing more will be read
    // The result, valid when both have returned.
    RomStatus status;
    const RomInfo *info; // the matching row, or NULL
    uint8_t sha1[20];
    uint64_t start_us;                         // when rom_read() began
    uint32_t part_us[ROM_PARTS], all_us, checked_us; // since then: each stage; 0 = never
    uint32_t read_us, hash_us, retries;
} RomRead;

#define ROM_PIECE (1u << 20)

// Opens the file and looks at its size. Takes no time. ROM_OK: r->fd and r->size are set.
RomStatus rom_open(const char *path, RomRead *r);
void rom_read(RomRead *r); // the slow part
void rom_hash(RomRead *r); // beside it or after it. Sets the result
void rom_close(RomRead *r); // only if rom_read() is not called after all
