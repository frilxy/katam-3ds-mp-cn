#include "gamemem.h"
#include "../../../probe/gbamap.h"
#include <stdio.h>

static char why[600];

static uint32_t pattern(uint32_t addr) { return addr * 2654435761u ^ 0x5A17C3FF; }

// Every word of the small areas, one word per page of the ROM and save area.
// Written first and read back afterwards, so two addresses that share memory show up.
static const char *wrong_area(void) {
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < GBAMAP_NUM_REGIONS; i++) {
            const GbamapRegion *r = &gbamap_regions[i];
            uint32_t step = r->base >= GBAMAP_ROM ? 0x1000 : 4;
            for (uint32_t a = r->base; a < r->base + r->size; a += step) {
                volatile uint32_t *p = (volatile uint32_t *)a;
                if (!pass) *p = pattern(a);
                else if (*p != pattern(a)) return r->name;
                else *p = 0;
            }
        }
    return NULL;
}

const char *gamemem_init(void) {
    const char *area = NULL;
    if (gbamap_init(GBAMAP_AUTO) && !(area = wrong_area())) return NULL;
    snprintf(why, sizeof why,
             "The game could not set up its memory. It needs a recent Luma3DS, and Luma's plugin loader turned off "
             "(Rosalina menu: L + D-Pad down + SELECT).\n\nDetails: %s%s",
             area ? "wrong contents in " : gbamap_error(), area ? area : "");
    return why;
}

uint8_t *gamemem_rom(size_t size) { return size <= 0x1000000 ? (uint8_t *)GBAMAP_ROM : NULL; }
void gamemem_rom_free(uint8_t *rom) { (void)rom; } // stays mapped until the program ends
bool gamemem_has_mirrors(void) { return gbamap_has_mirrors(); }
bool gamemem_has_zero_page(void) { return gbamap_has_zero_page(); }
const char *gamemem_warning(void) { return gbamap_warning(); }
