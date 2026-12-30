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
        snprintf(need + n, sizeof need - n, "%s%s", n ? " or " : "", rom_table[i].name);
    }
    switch (st) {
    case ROM_OK:
        snprintf(out, out_size, "ROM 校验通过: %s (%s)。", info ? info->name : "?", info ? info->code : "?");
        break;
    case ROM_MISSING:
        snprintf(out, out_size, "未找到 ROM。请将自己的美版 (%s) ROM 复制到 SD 卡。", need);
        break;
    case ROM_UNREADABLE:
        snprintf(out, out_size, "无法读取 ROM，请重新复制。");
        break;
    case ROM_UNSUPPORTED:
        snprintf(out, out_size, "当前版本为 %s，仅支持美版 (%s)。", info ? info->name : "?", need);
        break;
    case ROM_WRONG_SIZE:
        snprintf(out, out_size, "ROM 文件大小不正确。");
        break;
    case ROM_ALTERED:
        snprintf(out, out_size, "ROM 已损坏或打过补丁，请使用原版。");
        break;
    default:
        snprintf(out, out_size, "ROM 不匹配，仅支持美版 (%s)。", need);
        break;
    }
}

void memory_message(const char *error, char *out, size_t out_size) {
    int n = 0; // the first sentence, without what is in brackets
    while (error[n] && n < 76 && strncmp(error + n, " (", 2) && strncmp(error + n, ". ", 2) && strcmp(error + n, ".")) n++;
    snprintf(out, out_size, "You need a recent Luma3DS with the plugin loader off "
             "(L + D-Pad down + SELECT).\n\n%.*s", n, error);
}
