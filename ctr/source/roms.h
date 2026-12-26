// Which cartridge dumps are known, and which of them this build can run.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    const char *code; // four letters at 0xAC in the ROM
    uint32_t size;
    const char *sha1;
    bool supported;
} RomInfo;

extern const RomInfo rom_table[];
extern const int rom_table_count;
#define ROM_SIZE_MAX (16u << 20) // the size of every version

typedef enum {
    ROM_OK,
    ROM_MISSING,
    ROM_UNREADABLE,
    ROM_UNSUPPORTED, // known version, not runnable by this build
    ROM_WRONG_SIZE,
    ROM_ALTERED, // code of a known version, different contents
    ROM_UNKNOWN,
} RomStatus;

// code: 4 bytes from 0xAC, need not be printable. info gets the matching row or NULL.
RomStatus rom_identify(uint32_t size, const uint8_t sha1[20], const uint8_t code[4], const RomInfo **info);
void rom_message(RomStatus st, const RomInfo *info, char *out, size_t out_size);
// What to tell when the game's memory could not be set up. Of the error only what fits on the page.
void memory_message(const char *error, char *out, size_t out_size);
