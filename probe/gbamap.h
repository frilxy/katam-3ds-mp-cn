// The GBA memory map at its original addresses, on a New 3DS with Luma3DS.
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
} GbamapRoute;

typedef struct {
    u32 base, size;    // size is the GBA size; pages mapped are rounded up to 4 KB
    const char *name;
} GbamapRegion;

#define GBAMAP_NUM_REGIONS 8
extern const GbamapRegion gbamap_regions[GBAMAP_NUM_REGIONS]; // EWRAM..OAM, ROM, save

// Maps and zeroes everything. True on success. On failure nothing stays mapped
// and gbamap_error() says which region failed, how, and what to do.
bool gbamap_init(GbamapRoute route);
void gbamap_exit(void);            // safe to call twice; also runs by itself at exit()
const char *gbamap_error(void);
const char *gbamap_route_name(void);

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
