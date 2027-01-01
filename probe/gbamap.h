// The GBA memory map at its original addresses, on a 3DS with Luma3DS.
//
// Linking gbamap.c also replaces libctru's __system_allocateHeaps: the stock one
// puts the malloc heap at 0x08000000, where the ROM has to go. Ours starts it at
// 0x0A000000 and leaves enough memory unclaimed for the map.
#pragma once
#include <3ds.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GBAMAP_EWRAM  0x02000000u
#define GBAMAP_IWRAM  0x03000000u
#define GBAMAP_IO     0x04000000u
#define GBAMAP_PLTT   0x05000000u
#define GBAMAP_VRAM   0x06000000u
#define GBAMAP_OAM    0x07000000u
#define GBAMAP_ROM    0x08000000u
#define GBAMAP_SAVE   0x09000000u
#define GBAMAP_ROM_SPAN 0x01020000u // 16 MB ROM, 64 KB save, 64 KB of zeros for reads past the end
#define GBAMAP_HEAP_BASE 0x0A000000u

typedef enum {
    GBAMAP_AUTO = 0,   // ALIAS, then UNSAFE if it fails
    GBAMAP_ALIAS,      // Luma svcMapProcessMemoryEx: heap pages mapped a second time (396 KB of heap)
    GBAMAP_UNSAFE,     // Luma svcControlMemoryUnsafe: fresh pages; Azahar 2127 does not have it
    // May be added to any of these: leaves address 0 unmapped, so that an emulator reports
    // every access through a NULL pointer. Always so if gbamap.c is compiled with -DAUTOTEST.
    GBAMAP_NO_ZERO_PAGE = 0x100,
    GBAMAP_BIG_CALLS = 0x200,  // up to 1 MB of mirrors per call. Never seen to work; for the probe
} GbamapRoute;

typedef struct {
    u32 base, size;    // size is the GBA size; pages mapped are rounded up to 4 KB
    const char *name;
} GbamapRegion;

// What the kernel said before our heaps were allocated, in bytes: the limit for a program, what it counts
// against it (RESLIMIT_COMMIT), and what is in use in the APPLICATION region.
typedef struct { s64 limit, commit; u32 region; } GbamapMemory;
extern GbamapMemory gbamap_at_start;

#define GBAMAP_NUM_REGIONS 8
extern const GbamapRegion gbamap_regions[GBAMAP_NUM_REGIONS]; // EWRAM..OAM, ROM, save

// Maps and zeroes everything. True on success. On failure nothing stays mapped
// and gbamap_error() says which region failed, how, and what to do.
bool gbamap_init(GbamapRoute route);
void gbamap_exit(void);            // safe to call twice; also runs by itself at exit()
const char *gbamap_error(void);
const char *gbamap_route_name(void);

// Reads the original game makes and a GBA answers. Without these they stop a console:
//  - Mirrors: EWRAM again in all of 02000000-02FFFFFF, IWRAM in all of 03000000-03FFFFFF,
//    the upper 32 KB of VRAM at 06018000. The same pages, so no extra memory. The first
//    megabyte of each and the last copy are always tried, the others while less than 100 ms
//    have passed since the mapping began (1.5 s on an Old 3DS).
//  - One zeroed page at address 0, for fields read through a NULL pointer. Only a safety
//    net, and left out of test builds, see GBAMAP_NO_ZERO_PAGE. It is ordinary memory that
//    nobody saves or compares: a write there would stay.
// Neither is needed for gbamap_init() to succeed. gbamap_warning() says what is missing and why.
bool gbamap_has_mirrors(void);     // every copy
int  gbamap_copies(u32 base);      // of GBAMAP_EWRAM (up to 64) or GBAMAP_IWRAM (up to 512), original included
bool gbamap_big_calls(void);       // GBAMAP_BIG_CALLS was given and not refused
bool gbamap_has_zero_page(void);
const char *gbamap_warning(void); // "" if everything is there

// For the original and, of those that exist, the first three copies, two further up and the last:
// writes through each address of a page and reads through the others, before and after pushing
// the data out of the first-level cache. Puts everything back. Returns NULL, or the name of the
// area that is wrong. gbamap_init() has done it once.
const char *gbamap_check_mirrors(void);

// Optional, after loading the ROM: make a stray write to it crash at once.
Result gbamap_protect_rom(bool readonly);

// Luma3DS version as 0x00MMmmrr, or 0 without Luma. Emulators report 0.
u32  gbamap_luma_version(void);
bool gbamap_is_emulator(void);

// Raw Luma calls, for the probe.
Result lumaControlMemoryUnsafe(u32 *out, u32 addr, u32 size, u32 op, u32 perm);
Result lumaMapProcessMemoryEx(Handle dst, u32 dstAddr, Handle src, u32 srcAddr, u32 size, u32 flags);
Result lumaUnmapProcessMemoryEx(Handle process, u32 addr, u32 size);

#ifdef __cplusplus
}
#endif
