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

// The same pages at further addresses, as on a GBA. Not all of its mirrors: these share the
// 1 MB sections of their originals, so they need no further page tables.
//
// Cache: the first-level data cache is 16 KB. Even if it were a single way indexed by
// virtual address, only bits 12 and 13 could put two copies of one page into different
// sets. All addresses of a page here, heap included, are equal in these bits, so there is
// only ever one copy. The heap addresses are not used while mapped anyway.
static const struct { u8 region; u32 offset, base, size; } kMirrors[] = {
    { 0, 0,       GBAMAP_EWRAM + 0x40000, 0x40000 },
    { 0, 0,       GBAMAP_EWRAM + 0x80000, 0x40000 },
    { 0, 0,       GBAMAP_EWRAM + 0xC0000, 0x40000 },
    { 1, 0,       GBAMAP_IWRAM + 0x8000,  0x8000 },
    { 4, 0x10000, GBAMAP_VRAM + 0x18000,  0x8000 },
};
#define NUM_MIRRORS (int)(sizeof kMirrors / sizeof kMirrors[0])
#define COLOUR 0x4000u // backing memory starts at a multiple of this, for the same reason

// --- libctru heap placement -------------------------------------------------

extern char *fake_heap_start, *fake_heap_end;
void mappableInit(u32 addrMin, u32 addrMax);

u32 __ctru_heap, __ctru_linear_heap;
__attribute__((weak)) u32 __ctru_heap_size = 0;                      // 0: all that is left
__attribute__((weak)) u32 __ctru_linear_heap_size = 24 * 1024 * 1024;

// ROM span + low regions + room for memory the services allocate later.
#define HEAP_RESERVE (GBAMAP_ROM_SPAN + 0x64000u + 0x200000u)

void __system_allocateHeaps(void) {
    ResourceLimitType type = RESLIMIT_COMMIT;
    s64 limit = 0, used = 0;
    Handle rl = 0;
    if (R_FAILED(svcGetResourceLimit(&rl, CUR_PROCESS_HANDLE))) svcBreak(USERBREAK_PANIC);
    svcGetResourceLimitLimitValues(&limit, rl, &type, 1);
    svcGetResourceLimitCurrentValues(&used, rl, &type, 1);
    svcCloseHandle(rl);

    u32 avail = (u32)(limit - used) & ~0xFFFu;
    u32 fixed = HEAP_RESERVE + PAGE_UP(__ctru_linear_heap_size);
    __ctru_linear_heap_size = PAGE_UP(__ctru_linear_heap_size);
    if (avail < fixed + 0x400000u) svcBreak(USERBREAK_PANIC); // not in 124 MB mode
    u32 heap = avail - fixed;
    if (__ctru_heap_size && PAGE_UP(__ctru_heap_size) < heap) heap = PAGE_UP(__ctru_heap_size);
    if (heap > OS_HEAP_AREA_END - GBAMAP_HEAP_BASE) heap = OS_HEAP_AREA_END - GBAMAP_HEAP_BASE;
    __ctru_heap_size = heap;

    if (R_FAILED(svcControlMemory(&__ctru_heap, GBAMAP_HEAP_BASE, 0, heap,
                                  MEMOP_ALLOC, MEMPERM_READWRITE)))
        svcBreak(USERBREAK_PANIC);
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size,
                                  MEMOP_ALLOC_LINEAR, MEMPERM_READWRITE)))
        svcBreak(USERBREAK_PANIC);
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
static bool sMirrored[NUM_MIRRORS];
static u8 *sZeroPage;            // backing of the page at address 0
static bool sRomMapped;
static char sError[400], sWarning[300];

const char *gbamap_error(void) { return sError; }
const char *gbamap_warning(void) { return sWarning; }
bool gbamap_has_zero_page(void) { return sZeroPage != NULL; }

bool gbamap_has_mirrors(void) {
    for (int i = 0; i < NUM_MIRRORS; i++)
        if (!sMirrored[i]) return false;
    return true;
}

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
    snprintf(sWarning + n, sizeof sWarning - n, "%s 0x%08lX is not there (%08lX). ", what, base, rc);
}

// An emulator without the call reports success and maps nothing, so ask the kernel.
static bool is_mapped(u32 base, u32 size) {
    MemInfo mi = {0};
    PageInfo pi;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, base)) && mi.state != MEMSTATE_FREE &&
           mi.base_addr + mi.size - base >= size;
}

static bool map_again(u32 base, const void *backing, u32 size, Result *rc) {
    MemInfo mi = {0};
    PageInfo pi;
    *rc = svcQueryMemory(&mi, &pi, base);
    if (R_FAILED(*rc) || mi.state != MEMSTATE_FREE || mi.base_addr + mi.size - base < size) return false;
    *rc = lumaMapProcessMemoryEx(CUR_PROCESS_HANDLE, base, CUR_PROCESS_HANDLE, (u32)backing, size, 1 /* private */);
    return R_SUCCEEDED(*rc) && is_mapped(base, size);
}

static void map_extras(GbamapRoute route, bool zero_page) {
    Result rc = 0;
    for (int i = 0; i < NUM_MIRRORS; i++) {
        // The spare route has no backing memory that could be mapped again.
        const u8 *backing = route == GBAMAP_ALIAS ? sBacking[kMirrors[i].region] : NULL;
        sMirrored[i] = backing && map_again(kMirrors[i].base, backing + kMirrors[i].offset, kMirrors[i].size, &rc);
        if (!sMirrored[i]) warn("Mirror", kMirrors[i].base, rc);
    }
    if (!zero_page) return;
    // Neither Luma nor libctru documents whether the kernel accepts address 0.
    sZeroPage = memalign(COLOUR, 0x1000);
    if (sZeroPage) memset(sZeroPage, 0, 0x1000);
    if (!sZeroPage || !map_again(0, sZeroPage, 0x1000, &rc)) {
        free(sZeroPage);
        sZeroPage = NULL;
        warn("Page", 0, rc);
    }
}

// Before unmap_low(): it frees the memory behind the mirrors. Memory that is still
// mapped somewhere must not be given back, so then it is kept for good.
static void unmap_extras(void) {
    if (sZeroPage && R_SUCCEEDED(lumaUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, 0, 0x1000))) free(sZeroPage);
    sZeroPage = NULL;
    for (int i = NUM_MIRRORS - 1; i >= 0; i--) {
        if (sMirrored[i] && R_FAILED(lumaUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, kMirrors[i].base, kMirrors[i].size)))
            sBacking[kMirrors[i].region] = NULL;
        sMirrored[i] = false;
    }
}

static void unmap_low(GbamapRoute route, int count) {
    for (int i = count - 1; i >= 0; i--) {
        u32 base = gbamap_regions[i].base, size = PAGE_UP(gbamap_regions[i].size), out;
        if (route == GBAMAP_UNSAFE) {
            lumaControlMemoryUnsafe(&out, base, size, MEMOP_FREE, 0);
        } else {
            if (R_SUCCEEDED(lumaUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, base, size))) free(sBacking[i]);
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
                                        (u32)sBacking[i], size, 1 /* private */);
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

const char *gbamap_check_mirrors(void) {
    static u32 kept[64];
    const char *wrong = NULL;
    for (int first = 0; first < NUM_MIRRORS;) {
        // All addresses of one block of pages: the original and the mirrors that follow in the table.
        const GbamapRegion *r = &gbamap_regions[kMirrors[first].region];
        u32 view[1 + NUM_MIRRORS] = { r->base + kMirrors[first].offset }, size = kMirrors[first].size;
        int views = 1, next = first;
        for (; next < NUM_MIRRORS && kMirrors[next].region == kMirrors[first].region; next++)
            if (sMirrored[next]) view[views++] = kMirrors[next].base;
        first = next;
        int pages = (int)(size >> 12);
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
    route &= ~GBAMAP_NO_ZERO_PAGE;
    if (sRoute != GBAMAP_AUTO) return true;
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
