// Layout, from the game's save code: a head and three files, each part twice in a row.
//   part: checksum of 8 bytes (sum of the data's halfwords, its complement, the complement + 1, 0), data
//   head: an unused halfword, the number of the last file
//   file: flags, state of the world, visited rooms, treasures, two sets of encounters, stage of the story
#include "katam_save.h"
#include <string.h>

enum {
    CHECK = 8,
    HEAD = CHECK + 4,
    WORLD = 0x20,          // 32 words
    ROOMS = 0xA0,          // 287 halfwords, bit 15: visited
    CHESTS = 0x2DE,        // 16 bytes, one bit each
    SHARDS = CHESTS + 16,  // 8 bits
    MAPS = SHARDS + 12,    // 10 bits, the first for the tutorial
    STORY = 0x30A,         // halfword
    DATA = 0x30C,
    FILE_PART = CHECK + DATA,
    FILES = 2 * HEAD,
    USED_AREA = FILES + 6 * FILE_PART,
    ROOM_FIRST = 8, ROOM_COUNT = 272, // the rooms that count; those before are the tutorial and the start of the hub
    STORY_HUB = 300,       // the tutorial and the first cutscene are over
    STORY_WON = 9999,
};
_Static_assert(USED_AREA == KATAM_SAVE_USED, "layout");

static unsigned get16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void checksum(uint8_t out[CHECK], const uint8_t *data, int size)
{
    unsigned sum = 0;

    for (int i = 0; i < size; i += 2)
        sum += get16(data + i);
    put16(out, sum);
    put16(out + 2, ~sum);
    put16(out + 4, ~sum + 1);
    put16(out + 6, 0);
}

static bool sound(const uint8_t *part, int size)
{
    uint8_t want[CHECK];

    checksum(want, part + CHECK, size - CHECK);
    return !memcmp(part, want, CHECK);
}

// The copy that the game would use, or NULL. It takes the first sound one.
static const uint8_t *pick(const uint8_t *part, int size)
{
    return sound(part, size) ? part : sound(part + size, size) ? part + size : NULL;
}

static int file_at(int file) { return FILES + file * 2 * FILE_PART; }

static bool all(const uint8_t *p, int n, uint8_t value)
{
    while (n && *p == value)
        p++, n--;
    return !n;
}

static int bits(const uint8_t *p, int n)
{
    int count = 0;

    for (int i = 0; i < n * 8; i++)
        count += p[i >> 3] >> (i & 7) & 1;
    return count;
}

static int percent(const uint8_t *data)
{
    int rooms = 0, n = 39 * bits(data + CHESTS, 16) / 84;

    for (int i = ROOM_FIRST; i < ROOM_FIRST + ROOM_COUNT; i++)
        rooms += data[ROOMS + 2 * i + 1] >> 7;
    n += 37 * rooms / ROOM_COUNT;
    for (int i = 1; i < 16; i++)
        n += !all(data + WORLD + 4 * i, 4, 0);
    return n + bits(data + SHARDS, 1) + (get16(data + STORY) >= STORY_WON);
}

static KatamSaveKind kind(const uint8_t *image)
{
    for (int i = 0; i < 3; i++)
        if (pick(image + file_at(i), FILE_PART))
            return KATAM_SAVE_OK;
    return all(image, USED_AREA, 0xFF) || all(image, USED_AREA, 0) ? KATAM_SAVE_BLANK : KATAM_SAVE_BAD;
}

KatamSaveKind katam_save_files(const uint8_t image[KATAM_SAVE_SIZE], KatamSaveFile out[3], int *last)
{
    KatamSaveKind what = kind(image);
    const uint8_t *head = pick(image, HEAD);
    unsigned number = head ? get16(head + CHECK + 2) : 3;

    *last = number < 3 ? (int)number : -1;
    for (int i = 0; i < 3; i++) {
        const uint8_t *at = image + file_at(i), *file = pick(at, FILE_PART);

        out[i].valid = file != NULL;
        out[i].used = file ? !all(file + CHECK, DATA, 0) : what != KATAM_SAVE_BLANK;
        out[i].percent = file ? (uint8_t)percent(file + CHECK) : 0;
    }
    return what;
}

void katam_save_found(const uint8_t image[KATAM_SAVE_SIZE], int file, int *chests, int *shards)
{
    const uint8_t *part = file < 0 || file > 2 ? NULL : pick(image + file_at(file), FILE_PART);

    *chests = part ? bits(part + CHECK + CHESTS, 16) : 0;
    *shards = part ? bits(part + CHECK + SHARDS, 1) : 0;
    if (*chests > KATAM_CHESTS)
        *chests = KATAM_CHESTS;
}

void katam_save_treasures(const uint8_t image[KATAM_SAVE_SIZE], int file, uint8_t out[KATAM_SAVE_TREASURES])
{
    const uint8_t *part = file < 0 || file > 2 ? NULL : pick(image + file_at(file), FILE_PART);

    memset(out, 0, KATAM_SAVE_TREASURES);
    if (part)
        memcpy(out, part + CHECK + CHESTS, KATAM_SAVE_TREASURES);
}

static void write_head(uint8_t *image, unsigned unused, int last)
{
    put16(image + CHECK, unused);
    put16(image + CHECK + 2, (unsigned)last);
    checksum(image, image + CHECK, HEAD - CHECK);
    memcpy(image + HEAD, image, HEAD);
}

static void empty_file(uint8_t *at)
{
    memset(at, 0, 2 * FILE_PART);
    checksum(at, at + CHECK, DATA);
    checksum(at + FILE_PART, at + CHECK, DATA);
}

unsigned katam_save_repair(uint8_t image[KATAM_SAVE_SIZE])
{
    bool blank = kind(image) == KATAM_SAVE_BLANK;
    const uint8_t *head = pick(image, HEAD);
    unsigned lost = 0;

    if (!head)
        write_head(image, 0, 0);
    else if (head != image)
        memcpy(image, head, HEAD);
    for (int i = 0; i < 3; i++) {
        uint8_t *at = image + file_at(i);
        const uint8_t *good = pick(at, FILE_PART);

        if (!good) {
            empty_file(at);
            lost |= 1u << i;
        } else if (good != at) {
            memcpy(at, good, FILE_PART);
        }
    }
    return blank ? 0 : lost;
}

bool katam_save_copy_file(uint8_t dst[KATAM_SAVE_SIZE], int dst_file, const uint8_t src[KATAM_SAVE_SIZE], int src_file)
{
    const uint8_t *from, *head;
    KatamSaveKind what;
    uint8_t *to;

    if (dst_file < 0 || dst_file > 2 || src_file < 0 || src_file > 2)
        return false;
    from = pick(src + file_at(src_file), FILE_PART);
    what = kind(dst);
    if (!from || all(from + CHECK, DATA, 0) || what == KATAM_SAVE_BAD)
        return false;
    if (what == KATAM_SAVE_BLANK)
        katam_save_repair(dst);
    to = dst + file_at(dst_file);
    memmove(to, from, FILE_PART); // both may be the same image
    memcpy(to + FILE_PART, to, FILE_PART);
    head = pick(dst, HEAD);
    write_head(dst, head ? get16(head + CHECK) : 0, dst_file);
    return true;
}

int katam_save_changed(const uint8_t before[KATAM_SAVE_SIZE], const uint8_t after[KATAM_SAVE_SIZE])
{
    int changed = -1;

    for (int i = 0; i < 3; i++) {
        const uint8_t *a = pick(before + file_at(i), FILE_PART), *b = pick(after + file_at(i), FILE_PART);

        if (a && b ? !memcmp(a + CHECK, b + CHECK, DATA) : a ? all(a + CHECK, DATA, 0) : !b || all(b + CHECK, DATA, 0))
            continue;
        if (changed >= 0)
            return -1;
        changed = i;
    }
    return changed;
}

bool katam_save_finish_tutorial(uint8_t image[KATAM_SAVE_SIZE])
{
    // The start of the hub, then the three rooms of the tutorial: visited, and their first door or chest opened.
    static const uint16_t rooms[] = { 0x8000, 0x0001, 0x8001, 0x8001 };
    const uint8_t *head, *good;
    uint8_t *file, *data;
    int last;

    if (kind(image) == KATAM_SAVE_BLANK)
        katam_save_repair(image);
    head = pick(image, HEAD);
    last = head ? (int)get16(head + CHECK + 2) : 3;
    if (last > 2)
        return false;
    file = image + file_at(last);
    data = file + CHECK;
    good = pick(file, FILE_PART);
    if (!good)
        return false;
    if (good[CHECK + CHESTS] & 1 && get16(good + CHECK + STORY) >= STORY_HUB)
        return true;
    if (good != file)
        memcpy(file, good, FILE_PART);
    for (int i = 0; i < 4; i++)
        put16(data + ROOMS + 2 * i, get16(data + ROOMS + 2 * i) | rooms[i]);
    data[CHESTS] |= 1;
    data[MAPS] |= 1;
    if (get16(data + STORY) < STORY_HUB)
        put16(data + STORY, STORY_HUB);
    checksum(file, data, DATA);
    memcpy(file + FILE_PART, file, FILE_PART);
    return true;
}
