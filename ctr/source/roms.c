#include "roms.h"
#include <stdio.h>
#include <string.h>

const RomInfo rom_table[] = {
    // name     code    size      SHA-1                                       supported
    {"USA",    "B8KE", 16777216, "274b102b6d940f46861a92b4e65f89a51815c12c", true},
    {"Europe", "B8KP", 16777216, "6f478a455383a2a12378f292581dfd7300300700", false},
};
const int rom_table_count = sizeof rom_table / sizeof rom_table[0];

static bool sha1_equals(const uint8_t sha1[20], const char *hex) {
    char text[41];
    for (int i = 0; i < 20; i++) snprintf(text + i * 2, 3, "%02x", sha1[i]);
    return strcmp(text, hex) == 0;
}

RomStatus rom_identify(uint32_t size, const uint8_t sha1[20], const uint8_t code[4], const RomInfo **info) {
    *info = NULL;
    for (int i = 0; i < rom_table_count; i++) {
        const RomInfo *r = &rom_table[i];
        if (size == r->size && sha1_equals(sha1, r->sha1)) {
            *info = r;
            return r->supported ? ROM_OK : ROM_UNSUPPORTED;
        }
    }
    for (int i = 0; i < rom_table_count; i++) {
        if (memcmp(code, rom_table[i].code, 4) == 0) {
            *info = &rom_table[i];
            return size == rom_table[i].size ? ROM_ALTERED : ROM_WRONG_SIZE;
        }
    }
    return ROM_UNKNOWN;
}

void rom_message(RomStatus st, const RomInfo *info, char *out, size_t out_size) {
    char need[96] = "";
    for (int i = 0; i < rom_table_count; i++) {
        if (!rom_table[i].supported) continue;
        size_t n = strlen(need);
        snprintf(need + n, sizeof need - n, "%s%s (%s)", n ? " or " : "", rom_table[i].name, rom_table[i].code);
    }
    const char *name = info ? info->name : "?", *code = info ? info->code : "?";
    switch (st) {
    case ROM_OK:
        snprintf(out, out_size, "ROM is good: %s (%s).", name, code);
        break;
    case ROM_MISSING:
        snprintf(out, out_size, "No ROM found. Copy your own dump of the game, version %s, to the SD card.", need);
        break;
    case ROM_UNREADABLE:
        snprintf(out, out_size, "The ROM file could not be read. Check the SD card and copy the file again.");
        break;
    case ROM_UNSUPPORTED:
        snprintf(out, out_size, "This is the %s version (%s). It is a good dump, but this build does not support that "
                 "version yet. It needs %s.", name, code, need);
        break;
    case ROM_WRONG_SIZE:
        snprintf(out, out_size, "This looks like the %s version (%s), but the file is the wrong size. Dump the "
                 "cartridge again.", name, code);
        break;
    case ROM_ALTERED:
        snprintf(out, out_size, "This looks like the %s version (%s), but its contents do not match a clean dump. "
                 "Patched or damaged files do not work.", name, code);
        break;
    default:
        snprintf(out, out_size, "This file is not a known version of the game. It needs %s.", need);
        break;
    }
}

void memory_message(const char *error, char *out, size_t out_size) {
    int n = 0; // the first sentence, without what is in brackets
    while (error[n] && n < 76 && strncmp(error + n, " (", 2) && strncmp(error + n, ". ", 2) && strcmp(error + n, ".")) n++;
    snprintf(out, out_size, "The game's memory could not be set up. It needs a recent Luma3DS, with the plugin loader off "
             "(L + D-Pad down + SELECT).\n\n%.*s", n, error);
}
