#include "gbamap.h"
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE_UP(n) (((n) + 0xFFFu) & ~0xFFFu)
#define NUM_LOW 6 // the first six regions need Luma; ROM and save do not

const GbamapRegion gbamap_regions[GBAMAP_NUM_REGIONS] = {
    { GBAMAP_EWRAM, 0x40000,   "EWRAM" },
    { GBAMAP_IWRAM, 0x8000,    "IWRAM" },
    { GBAMAP_IO,    0x400,     "I/O" },
    { GBAMAP_PLTT,  0x400,     "palette" },
    { GBAMAP_VRAM,  0x18000,   "VRAM" },
    { GBAMAP_OAM,   0x400,     "OAM" },
    { GBAMAP_ROM,   0x1000000, "ROM" },
    { GBAMAP_SAVE,  0x10000,   "save" },
};

// The same pages at further addresses, as on a GBA: a whole number of copies from base to end.
// The ranges of EWRAM and IWRAM are complete, that of VRAM only covers its first 128 KB.
//
// Cache: the first-level data cache is 16 KB. Even if it were a single way indexed by
// virtual address, only bits 12 and 13 could put two copies of one page into different
// sets. All addresses of a page here, heap included, are equal in these bits, because the
// copies are 32 or 256 KB apart. So there is only ever one copy in the cache. The heap
// addresses are not used by the program while mapped anyway.
static const struct { u8 region; u32 offset, unit, base, end; } kMirrors[] = {
    { 0, 0,       0x40000, GBAMAP_EWRAM + 0x40000, 0x03000000 },
    { 1, 0,       0x8000,  GBAMAP_IWRAM + 0x8000,  0x04000000 },
    { 4, 0x10000, 0x8000,  GBAMAP_VRAM + 0x18000,  GBAMAP_VRAM + 0x20000 },
};
#define NUM_MIRRORS (int)(sizeof kMirrors / sizeof kMirrors[0])
#define SECTION 0x100000u // what one second-level page table describes; the longest range of GBAMAP_BIG_CALLS
#define MAP_LIMIT_MS 100  // for everything together; then the game starts with the copies there are
#define MAP_LIMIT_SMALL_MS 1500 // on an Old 3DS, where each call takes longer and nobody counts on a quick start
#define COLOUR 0x4000u // backing memory starts at a multiple of this, for the same reason

// --- libctru heap placement -------------------------------------------------

extern char *fake_heap_start, *fake_heap_end;
void mappableInit(u32 addrMin, u32 addrMax);

u32 __ctru_heap, __ctru_linear_heap;
__attribute__((weak)) u32 __ctru_heap_size = 0;                      // 0: all that is left
__attribute__((weak)) u32 __ctru_linear_heap_size = 24 * 1024 * 1024;

// An Old 3DS gives an application 64 MB, a New one 124. Its textures and sound need less than 4 MB of the linear memory.
#define SMALL_LIMIT (100 * 1024 * 1024)
#define SMALL_LINEAR (8 * 1024 * 1024)
static bool sSmall;
GbamapMemory gbamap_at_start;

// ROM span + low regions + room for memory the services allocate later.
#define HEAP_RESERVE (GBAMAP_ROM_SPAN + 0x64000u + 0x200000u)

static char *add(char *to, const char *text) {
    while (*text) *to++ = *text++;
    return to;
}

static char *add_hex(char *to, u32 v) {
    for (int i = 28; i >= 0; i -= 4) *to++ = "0123456789ABCDEF"[v >> i & 15];
    return to;
}

// Nothing can be shown yet, so at least a line on the SD card, where the log of an Old 3DS is. No printf and no
// malloc: the C library is not ready either. The console then says that the program has stopped.
static void refused(const char *what, Result r, u32 limit, u32 used) {
    static char s[200];
    Handle f;
    u64 at = 0;
    u32 n;
    if (R_SUCCEEDED(srvInit()) && R_SUCCEEDED(fsInit())) {
        FS_Archive sd;
        if (R_SUCCEEDED(FSUSER_OpenArchive(&sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) { // else there is no card
            FSUSER_CreateDirectory(sd, fsMakePath(PATH_ASCII, "/3ds"), 0);
            FSUSER_CreateDirectory(sd, fsMakePath(PATH_ASCII, "/3ds/katam"), 0);
            if (R_SUCCEEDED(FSUSER_OpenFile(&f, sd, fsMakePath(PATH_ASCII, "/3ds/katam/old3ds.txt"), FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) {
                FSFILE_GetSize(f, &at);
                char *e = add(add(s, "\nSTOPPED before the first page, E0: "), what);
                e = add_hex(add(e, " refused, result "), (u32)r);
                e = add_hex(add(e, ". Bytes for a program (hex) "), limit);
                e = add(add_hex(add(e, ", used "), used), "\n");
                FSFILE_Write(f, &n, at, s, (u32)(e - s), FS_WRITE_FLUSH);
                FSFILE_Close(f);
            }
            FSUSER_CloseArchive(sd);
        }
    }
    svcBreak(USERBREAK_PANIC);
}

void __system_allocateHeaps(void) {
    ResourceLimitType type = RESLIMIT_COMMIT;
    s64 limit = 0, used = 0;
    Handle rl = 0;
    Result r = svcGetResourceLimit(&rl, CUR_PROCESS_HANDLE);
    if (R_FAILED(r)) refused("resource limit", r, 0, 0);
    svcGetResourceLimitLimitValues(&limit, rl, &type, 1);
    svcGetResourceLimitCurrentValues(&used, rl, &type, 1);
    svcCloseHandle(rl);
    gbamap_at_start = (GbamapMemory){limit, used, osGetMemRegionUsed(MEMREGION_APPLICATION)};

    sSmall = limit < SMALL_LIMIT;
    if (sSmall && __ctru_linear_heap_size > SMALL_LINEAR) __ctru_linear_heap_size = SMALL_LINEAR;
    u32 avail = (u32)(limit - used) & ~0xFFFu;
    u32 fixed = HEAP_RESERVE + PAGE_UP(__ctru_linear_heap_size);
    __ctru_linear_heap_size = PAGE_UP(__ctru_linear_heap_size);
    if (avail < fixed + 0x400000u) refused("too little memory, start", 0, (u32)limit, (u32)used);
    u32 heap = avail - fixed;
    if (__ctru_heap_size && PAGE_UP(__ctru_heap_size) < heap) heap = PAGE_UP(__ctru_heap_size);
    if (heap > OS_HEAP_AREA_END - GBAMAP_HEAP_BASE) heap = OS_HEAP_AREA_END - GBAMAP_HEAP_BASE;
    __ctru_heap_size = heap;

    r = svcControlMemory(&__ctru_heap, GBAMAP_HEAP_BASE, 0, heap, MEMOP_ALLOC, MEMPERM_READWRITE);
    if (R_FAILED(r)) refused("heap", r, (u32)limit, (u32)used);
    r = svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size, MEMOP_ALLOC_LINEAR, MEMPERM_READWRITE);
    if (R_FAILED(r)) refused("linear memory", r, (u32)limit, (u32)used);
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
    fake_heap_start = (char *)__ctru_heap;
    fake_heap_end = fake_heap_start + heap;
}

// --- environment ------------------------------------------------------------

u32 gbamap_luma_version(void) {
    s64 v = 0;
    if (R_FAILED(svcGetSystemInfo(&v, 0x10000, 0))) return 0;
    // Luma packs major in bits 24-31, minor in 16-23, revision in 8-15.
    return (u32)v >> 8;
}

bool gbamap_is_emulator(void) {
    s64 v = 0;
    return R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v != 0;
}

// --- the map ----------------------------------------------------------------

static GbamapRoute sRoute;       // AUTO means not mapped
static u8 *sBacking[NUM_LOW];    // ALIAS only
static struct { u32 base, end; } sRange[NUM_MIRRORS][2]; // mapped: upwards from the original, and the last copy
static bool sBigCalls;           // GBAMAP_BIG_CALLS; off once the kernel refused one
static u64 sStarted;             // when the mapping began, in ticks
static u8 *sZeroPage;            // backing of the page at address 0
static bool sRomMapped;
static char sError[400], sWarning[400];

const char *gbamap_error(void) { return sError; }
const char *gbamap_warning(void) { return sWarning; }
bool gbamap_has_zero_page(void) { return sZeroPage != NULL; }

// Where the upper range starts, or the end if there is none.
static u32 last_copy(int i) { return sRange[i][1].end ? sRange[i][1].base : kMirrors[i].end; }

bool gbamap_has_mirrors(void) {
    for (int i = 0; i < NUM_MIRRORS; i++)
        if (sRange[i][0].end != last_copy(i)) return false;
    return true;
}

int gbamap_copies(u32 base) {
    int n = 1;
    for (int i = 0; i < NUM_MIRRORS; i++)
        for (int k = 0; k < 2; k++)
            if (gbamap_regions[kMirrors[i].region].base == base)
                n += (int)((sRange[i][k].end - sRange[i][k].base) / kMirrors[i].unit);
    return n;
}

bool gbamap_big_calls(void) { return sBigCalls; }

const char *gbamap_route_name(void) {
    return sRoute == GBAMAP_UNSAFE ? "svcControlMemoryUnsafe"
         : sRoute == GBAMAP_ALIAS  ? "svcMapProcessMemoryEx" : "not mapped";
}

static void fail(const char *fmt, ...) {
    size_t n = strlen(sError);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(sError + n, sizeof sError - n, fmt, ap);
    va_end(ap);
}

static bool range_free(const char *name, u32 base, u32 size) {
    MemInfo mi;
    PageInfo pi;
    Result rc = svcQueryMemory(&mi, &pi, base);
    if (R_FAILED(rc)) {
        fail("%s 0x%08lX: svcQueryMemory failed %08lX. ", name, base, rc);
        return false;
    }
    if (mi.state != MEMSTATE_FREE || mi.base_addr + mi.size - base < size) {
        fail("%s 0x%08lX: already in use (block 0x%08lX+0x%lX state %lu). A Luma plugin "
             "(.3gx) uses 0x06000000-0x07FFFFFF: turn the plugin loader off. ",
             name, base, mi.base_addr, mi.size, (u32)mi.state);
        return false;
    }
    return true;
}

static void warn(const char *what, u32 base, Result rc) {
    size_t n = strlen(sWarning);
    snprintf(sWarning + n, sizeof sWarning - n, "%s 0x%08lX: not there (%08lX). ", what, base, rc);
}

// An emulator without the call reports success and maps nothing, so ask the kernel.
static bool is_mapped(u32 base, u32 size) {
    MemInfo mi = {0};
    PageInfo pi;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, base)) && mi.state != MEMSTATE_FREE &&
           mi.base_addr + mi.size - base >= size;
}

static bool is_free(u32 base, u32 size) {
    MemInfo mi = {0};
    PageInfo pi;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, base)) && mi.state == MEMSTATE_FREE &&
           mi.base_addr + mi.size - base >= size;
}

// Flags of svcMapProcessMemoryEx. Not 1, "private": when the program ends, the kernel takes the size of all its private
// memory off what it has counted for programs (RESLIMIT_COMMIT). It never counted these copies, 32 MB in all, and if the
// sum is larger than the count it takes off nothing. Then this program's code and stack stayed counted after every run.
#define MAP_SHARED 0

static bool map_again(u32 base, const void *backing, u32 size, bool known_free, Result *rc) {
    *rc = 0;
    if (!known_free && !is_free(base, size)) return false;
    *rc = lumaMapProcessMemoryEx(CUR_PROCESS_HANDLE, base, CUR_PROCESS_HANDLE, (u32)backing, size, MAP_SHARED);
    return R_SUCCEEDED(*rc) && is_mapped(base, size);
}

static int limit_ms(void) { return sSmall ? MAP_LIMIT_SMALL_MS : MAP_LIMIT_MS; }
static bool out_of_time(void) {
    return svcGetSystemTick() - sStarted >= (u64)limit_ms() * (SYSCLOCK_ARM11 / 1000);
}

// Copies of mirror i, upwards from the last one that is there, until `end` or, if `timed`,
// until the time is up. False: one was refused.
static bool map_copies(int i, u32 end, bool timed, Result *rc) {
    u32 *at = &sRange[i][0].end, unit = kMirrors[i].unit, first = kMirrors[i].base - unit;
    const u8 *backing = sBacking[kMirrors[i].region] + kMirrors[i].offset;
    bool all_free = *at < end && is_free(*at, end - *at); // usually, and then one question is enough
    while (*at < end && !(timed && out_of_time())) {
        // One copy per call. With GBAMAP_BIG_CALLS what is there already is mapped again as a
        // whole, up to 1 MB: far fewer calls, and Luma flushes the caches in each. Azahar refuses
        // that, because it only takes a source that was mapped in one piece.
        u32 size = *at - first;
        if (size > SECTION) size = SECTION;
        if (size > end - *at) size = end - *at;
        if (size > unit && sBigCalls && !map_again(*at, (const void *)first, size, all_free, rc)) sBigCalls = false;
        if (size == unit || !sBigCalls) {
            size = unit;
            if (!map_again(*at, backing, size, all_free, rc)) return false;
        }
        *at += size;
    }
    return true;
}

static void map_extras(GbamapRoute route, bool zero_page) {
    Result rc = 0, why[NUM_MIRRORS] = {0};
    bool refused[NUM_MIRRORS], stopped = false;
    // The spare route has no backing memory that could be mapped again.
    bool can = route == GBAMAP_ALIAS;
    for (int i = 0; i < NUM_MIRRORS; i++) sRange[i][0].base = sRange[i][0].end = kMirrors[i].base;
    // The most useful copies first, in case the system runs out of something: the megabyte around
    // the original, then the last copy, where programs often look for the interrupt vector (03FFFFFC).
    for (int i = 0; i < NUM_MIRRORS; i++) {
        u32 near = (kMirrors[i].base & ~(SECTION - 1)) + SECTION;
        refused[i] = !can || !map_copies(i, near < kMirrors[i].end ? near : kMirrors[i].end, false, &why[i]);
    }
    for (int i = 0; can && i < NUM_MIRRORS; i++) {
        u32 last = kMirrors[i].end - kMirrors[i].unit;
        if (sRange[i][0].end < last &&
            map_again(last, sBacking[kMirrors[i].region] + kMirrors[i].offset, kMirrors[i].unit, false, &rc))
            sRange[i][1].base = last, sRange[i][1].end = kMirrors[i].end;
    }
    for (int i = 0; i < NUM_MIRRORS; i++) {
        if (!refused[i]) refused[i] = !map_copies(i, last_copy(i), true, &why[i]);
        if (refused[i]) warn("Mirrors from", sRange[i][0].end, why[i]);
        else if (sRange[i][0].end != last_copy(i)) stopped = true;
    }
    if (stopped) {
        size_t n = strlen(sWarning);
        snprintf(sWarning + n, sizeof sWarning - n, "Mirrors: stopped after %d ms with EWRAM %d of 64, IWRAM %d of 512. ",
                 limit_ms(), gbamap_copies(GBAMAP_EWRAM), gbamap_copies(GBAMAP_IWRAM));
    }
    if (!zero_page) return;
    // Neither Luma nor libctru documents whether the kernel accepts address 0.
    sZeroPage = memalign(COLOUR, 0x1000);
    if (sZeroPage) memset(sZeroPage, 0, 0x1000);
    if (!sZeroPage || !map_again(0, sZeroPage, 0x1000, false, &rc)) {
        free(sZeroPage);
        sZeroPage = NULL;
        warn("Page", 0, rc);
    }
}

// Not with svcUnmapProcessMemoryEx on a console. The kernel joins neighbouring copies into one block, up to 32 MB, and
// that call only takes whole blocks: it leaves them alone and reports success, or it needs an entry for every copy at
// once, of which the kernel has 601 for all programs: without a free one it stops the console. This call frees exactly what it is told, and
// no more than 1 MB at a time needs few entries. Emulators do not have it, but there the other one is exact.
static bool unmap(u32 base, u32 size) {
    if (gbamap_is_emulator()) {
        lumaUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, base, size);
    } else {
        for (u32 a = base, end = base + size, n, out; a < end; a += n) {
            n = SECTION - (a & (SECTION - 1));
            if (n > end - a) n = end - a;
            lumaControlMemoryUnsafe(&out, a, n, MEMOP_FREE, 0);
        }
    }
    return is_free(base, size);
}

// All together, or one copy after the other if that does not work.
static bool unmap_copies(u32 base, u32 size, u32 unit) {
    if (unmap(base, size)) return true;
    for (u32 a = base; a < base + size; a += unit)
        if (!is_free(a, unit)) unmap(a, unit);
    return is_free(base, size);
}

// Before unmap_low(): it frees the memory behind the mirrors. Memory that is still
// mapped somewhere must not be given back, so then it is kept for good.
static void unmap_extras(void) {
    if (sZeroPage && unmap(0, 0x1000)) free(sZeroPage);
    sZeroPage = NULL;
    for (int i = NUM_MIRRORS - 1; i >= 0; i--)
        for (int k = 1; k >= 0; k--) {
            u32 base = sRange[i][k].base, size = sRange[i][k].end - base;
            if (size && !unmap_copies(base, size, kMirrors[i].unit)) sBacking[kMirrors[i].region] = NULL;
            sRange[i][k].base = sRange[i][k].end = 0;
        }
}

static void unmap_low(GbamapRoute route, int count) {
    for (int i = count - 1; i >= 0; i--) {
        u32 base = gbamap_regions[i].base, size = PAGE_UP(gbamap_regions[i].size), out;
        if (route == GBAMAP_UNSAFE) {
            lumaControlMemoryUnsafe(&out, base, size, MEMOP_FREE, 0);
        } else {
            if (unmap(base, size)) free(sBacking[i]);
            sBacking[i] = NULL;
        }
    }
}

static bool map_low(GbamapRoute route) {
    for (int i = 0; i < NUM_LOW; i++) {
        const GbamapRegion *r = &gbamap_regions[i];
        u32 size = PAGE_UP(r->size), out = r->base;
        Result rc;
        if (!range_free(r->name, r->base, size)) { unmap_low(route, i); return false; }
        if (route == GBAMAP_UNSAFE) {
            // This call takes the memory region as given, so it must be named.
            rc = lumaControlMemoryUnsafe(&out, r->base, size,
                                         MEMOP_ALLOC | MEMOP_REGION_APP, MEMPERM_READWRITE);
        } else {
            sBacking[i] = memalign(COLOUR, size);
            if (!sBacking[i]) {
                fail("%s: no heap left for %lu KB. ", r->name, size >> 10);
                unmap_low(route, i);
                return false;
            }
            rc = lumaMapProcessMemoryEx(CUR_PROCESS_HANDLE, r->base, CUR_PROCESS_HANDLE,
                                        (u32)sBacking[i], size, MAP_SHARED);
        }
        if (R_FAILED(rc) || !is_mapped(r->base, size)) {
            const char *call = route == GBAMAP_UNSAFE ? "svcControlMemoryUnsafe" : "svcMapProcessMemoryEx";
            if (R_FAILED(rc)) fail("%s 0x%08lX: %s failed %08lX. ", r->name, r->base, call, rc);
            else fail("%s 0x%08lX: %s mapped nothing (not supported here). ", r->name, r->base, call);
            if (route == GBAMAP_ALIAS) { free(sBacking[i]); sBacking[i] = NULL; }
            unmap_low(route, i);
            return false;
        }
    }
    return true;
}

// Eight times the first-level cache, so nothing stays in it.
static void flush_by_reading(void) {
    for (u32 a = GBAMAP_ROM; a < GBAMAP_ROM + 0x20000; a += 32) (void)*(volatile u32 *)a;
}

static bool is_mirror(int i, u32 a) {
    return (a >= sRange[i][0].base && a < sRange[i][0].end) || (a >= sRange[i][1].base && a < sRange[i][1].end);
}

const char *gbamap_check_mirrors(void) {
    static u32 kept[64];
    const char *wrong = NULL;
    for (int i = 0; i < NUM_MIRRORS; i++) {
        // The original and, where they exist, the first copies, those at 1 MB and 8 MB, and the last.
        const GbamapRegion *r = &gbamap_regions[kMirrors[i].region];
        u32 unit = kMirrors[i].unit, first = kMirrors[i].base - unit, view[8] = { first };
        const u32 try[] = { first + unit, first + 2 * unit, first + 3 * unit, first + SECTION, first + 8 * SECTION,
                            kMirrors[i].end - unit };
        int views = 1, pages = (int)(unit >> 12);
        for (int k = 0; k < (int)(sizeof try / sizeof try[0]); k++)
            if (is_mirror(i, try[k]) && try[k] != view[views - 1]) view[views++] = try[k];
#define WORD(v, p) (*(volatile u32 *)(view[v] + ((u32)(p) << 12) + ((u32)(p) * 68 & 0xFFC)))
        for (int p = 0; p < pages; p++) kept[p] = WORD(0, p);
        for (int writer = 0; writer < views; writer++) {
            for (int v = 0; v < views; v++) // so that an old copy would be in the cache
                for (int p = 0; p < pages; p++) (void)WORD(v, p);
            for (int p = 0; p < pages; p++) WORD(writer, p) = 0x5A170000u + (u32)(writer * 256 + p);
            for (int pass = 0; pass < 2; pass++) {
                for (int v = 0; v < views; v++)
                    for (int p = 0; p < pages; p++)
                        if (WORD(v, p) != 0x5A170000u + (u32)(writer * 256 + p)) wrong = r->name;
                if (!pass) flush_by_reading();
            }
        }
        for (int p = 0; p < pages; p++) WORD(0, p) = kept[p];
#undef WORD
    }
    return wrong;
}

bool gbamap_init(GbamapRoute route) {
    bool zero_page = !(route & GBAMAP_NO_ZERO_PAGE);
#ifdef AUTOTEST
    zero_page = false;
#endif
    bool big_calls = route & GBAMAP_BIG_CALLS;
    route &= ~(GBAMAP_NO_ZERO_PAGE | GBAMAP_BIG_CALLS);
    if (sRoute != GBAMAP_AUTO) return true;
    sBigCalls = big_calls;
    sStarted = svcGetSystemTick();
    sError[0] = sWarning[0] = 0;
    if (!gbamap_luma_version() && !gbamap_is_emulator()) {
        fail("Luma3DS was not found. The low GBA addresses need its system calls.");
        return false;
    }

    u32 out;
    if (!range_free("ROM", GBAMAP_ROM, GBAMAP_ROM_SPAN)) return false;
    Result rc = svcControlMemory(&out, GBAMAP_ROM, 0, GBAMAP_ROM_SPAN, MEMOP_ALLOC, MEMPERM_READWRITE);
    if (R_FAILED(rc)) {
        fail("ROM and save 0x%08lX+0x%lX: svcControlMemory failed %08lX (%lu KB free).",
             (u32)GBAMAP_ROM, (u32)GBAMAP_ROM_SPAN, rc, osGetMemRegionFree(MEMREGION_APPLICATION) >> 10);
        return false;
    }
    sRomMapped = true;

    if (route != GBAMAP_UNSAFE && map_low(GBAMAP_ALIAS)) sRoute = GBAMAP_ALIAS;
    else if (route != GBAMAP_ALIAS && map_low(GBAMAP_UNSAFE)) sRoute = GBAMAP_UNSAFE;
    else { gbamap_exit(); return false; }

    // The heap pages behind the map must not be given back while still mapped twice.
    static bool registered;
    if (!registered) { atexit(gbamap_exit); registered = true; }

    // Zero, then prove both ends of every region are really there.
    for (int i = 0; i < GBAMAP_NUM_REGIONS; i++) {
        const GbamapRegion *r = &gbamap_regions[i];
        volatile u32 *lo = (volatile u32 *)r->base, *hi = (volatile u32 *)(r->base + r->size - 4);
        if (i < NUM_LOW) memset((void *)r->base, 0, PAGE_UP(r->size));
        *lo = 0xC0DEF00Du; *hi = 0x0BADCAFEu;
        if (*lo != 0xC0DEF00Du || *hi != 0x0BADCAFEu) {
            fail("%s 0x%08lX: mapped, but does not read back what was written.", r->name, r->base);
            gbamap_exit();
            return false;
        }
        *lo = 0; *hi = 0;
    }
    map_extras(sRoute, zero_page);
    const char *wrong = gbamap_check_mirrors();
    if (wrong) {
        fail("%s: its mirrors do not show the same memory.", wrong);
        gbamap_exit();
        return false;
    }
    return true;
}

Result gbamap_protect_rom(bool readonly) {
    u32 out;
    return svcControlMemory(&out, GBAMAP_ROM, 0, 0x1000000, MEMOP_PROT,
                            readonly ? MEMPERM_READ : MEMPERM_READWRITE);
}

void gbamap_exit(void) {
    u32 out;
    unmap_extras();
    if (sRoute != GBAMAP_AUTO) unmap_low(sRoute, NUM_LOW);
    sRoute = GBAMAP_AUTO;
    if (sRomMapped) svcControlMemory(&out, GBAMAP_ROM, 0, GBAMAP_ROM_SPAN, MEMOP_FREE, 0);
    sRomMapped = false;
}
