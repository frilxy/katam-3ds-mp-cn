#include "savegames.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIZE KATAM_SAVE_SIZE

// What all consoles begin with: nothing damaged in it, and the tutorial, which a session leaves out, done.
static bool make_ready(uint8_t *image) {
    katam_save_repair(image);
    return katam_save_finish_tutorial(image);
}

// --- Looking ---------------------------------------------------------------------------

static void look(SaveLook *l, const char *path, uint8_t *buf, bool online) {
    *l = (SaveLook){.file_now = -1};
    FileResult r = file_load_exact(path, buf, SIZE, NULL);
    l->unreadable = r == FILE_IO_ERROR;
    l->damaged = r == FILE_BAD_SIZE;
    if (r != FILE_OK) return;
    int last;
    KatamSaveKind kind = katam_save_files(buf, l->file, &last);
    l->crc = saveinfo_crc(buf, SIZE);
    l->damaged = kind == KATAM_SAVE_BAD;
    if (kind != KATAM_SAVE_OK) return;
    if (online) {
        l->file_now = last < 0 ? 0 : last; // the game takes the first one too
        l->there = l->file[l->file_now].valid && l->file[l->file_now].used;
        l->damaged = l->file[l->file_now].used && !l->file[l->file_now].valid;
        saveinfo_load(path, l->crc, &l->info);
        make_ready(buf);
        l->begins = saveinfo_crc(buf, SIZE);
        return;
    }
    for (int i = 0; i < 3; i++) l->there |= l->file[i].valid && l->file[i].used;
}

// The power went between a save and its .info: that write was the last one there was.
static void heal(SaveLook *l, const char *path, uint32_t played) {
    SaveInfo old;
    if (!l->there || l->info.ok || !saveinfo_read(path, &old)) return;
    l->info = (SaveInfo){.ok = true, .crc = l->crc, .played = played};
    saveinfo_store(path, &l->info);
}

static uint32_t played(const char *path) {
    SaveInfo i;
    saveinfo_read(path, &i);
    return i.played;
}

void savegames_look(const SavePaths *p, Saves *s) {
    int minutes;
    *s = (Saves){.last = -1, .own.unreadable = true, .group.unreadable = true, .single.unreadable = true};
    uint8_t *buf = malloc(SIZE);
    if (!buf) return;
    look(&s->own, p->own, buf, true);
    look(&s->group, p->group, buf, true);
    look(&s->single, p->single, buf, false);
    free(buf);
    uint32_t a = played(p->own), b = played(p->group), next = 1 + (a > b ? a : b);
    heal(&s->own, p->own, next);
    heal(&s->group, p->group, next);
    if (s->own.there && s->group.there) {
        s->order = saveinfo_compare(s->own.crc, &s->own.info, s->group.crc, &s->group.info, &minutes);
        if (s->order == SAVE_UNKNOWN) s->order = saveinfo_compare(s->own.begins, &s->own.info, s->group.begins, &s->group.info, &minutes);
        s->refused = s->own.info.ok && s->own.info.refused == s->group.crc;
        a = s->own.info.played, b = s->group.info.played;
        s->last = a > b || (a == b && s->order != SAVE_SHARED_NEWER) ? GAME_OWN : GAME_GROUP;
    } else if (s->own.there || s->group.there) {
        s->last = s->own.there ? GAME_OWN : GAME_GROUP;
    }
}

// --- Damaged files ---------------------------------------------------------------------------

bool savegames_repair(const char *path, uint8_t save[SIZE], char *news, size_t size) {
    char kept[SAVEINFO_PATH], which[24] = "";
    uint8_t *old = malloc(SIZE);
    if (!old) return false;
    memcpy(old, save, SIZE);
    unsigned lost = katam_save_repair(save);
    bool ok = !lost || saveinfo_keep(path, old, SIZE, NULL, kept);
    free(old);
    for (int i = 0; i < 3; i++)
        if (lost >> i & 1) snprintf(which + strlen(which), sizeof which - strlen(which), "%s%d", which[0] ? ", " : "", i + 1);
    if (lost) snprintf(news, size, "File %s of your save was damaged and is empty now. The old save stays on the SD card.", which);
    return ok;
}

// --- Starting an online game --------------------------------------------------------------

static const char unreadable[] = "The save could not be read, so nothing was started. Check the SD card.";

static const char *adopt(const SavePaths *p, uint8_t *shared, uint8_t *own) {
    SaveInfo mine = {0}, theirs;
    if (file_load_exact(p->group, shared, SIZE, NULL) != FILE_OK) return unreadable;
    FileResult r = file_load_exact(p->own, own, SIZE, NULL);
    if (r == FILE_IO_ERROR || (r == FILE_BAD_SIZE && !file_set_aside(p->own))) return unreadable;
    if (r == FILE_OK) saveinfo_load(p->own, saveinfo_crc(own, SIZE), &mine);
    saveinfo_load(p->group, saveinfo_crc(shared, SIZE), &theirs);
    if (r == FILE_OK && !memcmp(own, shared, SIZE)) return NULL; // it is there already
    return saveinfo_adopt(p->own, r == FILE_OK ? own : NULL, &mine, shared, &theirs, SIZE)
               ? NULL : "Your own multiplayer save could not be kept, so nothing was started. Check the SD card.";
}

static const char *from_single(const SavePaths *p, int file, uint8_t *out, uint8_t *buf) {
    FileResult r = file_load_exact(p->single, buf, SIZE, NULL);
    if (r == FILE_IO_ERROR) return unreadable;
    memset(out, 0xFF, SIZE); // the others get this one file and nothing else
    return r == FILE_OK && katam_save_copy_file(out, 0, buf, file) ? NULL : "This file cannot be used. Choose another game.";
}

const char *savegames_host(const SavePaths *p, GameSource from, int file, uint8_t *out, uint32_t *refused) {
    const char *why = NULL;
    uint8_t *buf = malloc(SIZE);
    *refused = 0;
    if (!buf) return "Not enough memory.";
    if (from != GAME_GROUP && file_load_exact(p->group, buf, SIZE, NULL) == FILE_OK) *refused = saveinfo_crc(buf, SIZE);
    if (from == GAME_NEW) memset(out, 0xFF, SIZE); // a new cartridge
    if (from == GAME_SINGLE) why = from_single(p, file, out, buf);
    if (from == GAME_GROUP) why = adopt(p, out, buf);
    if (from == GAME_OWN) {
        SaveInfo mine;
        if (file_load_exact(p->own, out, SIZE, NULL) != FILE_OK) why = unreadable;
        else if (*refused) { // do not ask about that one again
            uint32_t crc = saveinfo_crc(out, SIZE);
            if (!saveinfo_load(p->own, crc, &mine)) mine = (SaveInfo){.ok = true, .crc = crc};
            if (mine.refused != *refused) mine.refused = *refused, saveinfo_store(p->own, &mine);
        }
    }
    free(buf);
    // Here, so that all consoles get the same bytes. The save on the card stays as it is, and is kept when the
    // session writes for the first time, because it is another one then.
    if (!why && !make_ready(out)) why = "This game cannot be used. Choose another one.";
    return why;
}

bool savegames_ready(const uint8_t *save, size_t len, uint8_t *buf) {
    if (len != SIZE) return false;
    memcpy(buf, save, SIZE);
    return make_ready(buf) && !memcmp(buf, save, SIZE);
}

// --- From an online save to a file of the single player save ----------------------------------

static CopyResult copy(const SavePaths *p, const char *source, uint32_t crc, int file, char *kept, uint8_t *from, uint8_t *old, uint8_t *next) {
    KatamSaveFile files[3];
    int last;
    if (file_load_exact(source, from, SIZE, NULL) != FILE_OK || saveinfo_crc(from, SIZE) != crc) return COPY_NO_SOURCE;
    if (katam_save_files(from, files, &last) != KATAM_SAVE_OK) return COPY_NO_SOURCE;
    if (last < 0) last = 0;
    if (!files[last].valid || !files[last].used) return COPY_NO_SOURCE;

    FileResult r = file_load_exact(p->single, old, SIZE, NULL);
    if (r == FILE_IO_ERROR) return COPY_UNREADABLE;
    if (r == FILE_BAD_SIZE) return COPY_DAMAGED;
    if (r == FILE_MISSING) memset(old, 0xFF, SIZE);
    memcpy(next, old, SIZE);
    if (!katam_save_copy_file(next, file, from, last)) return COPY_DAMAGED;

    if (r == FILE_OK && !saveinfo_keep(p->single, old, SIZE, NULL, kept)) return COPY_NOT_KEPT;
    if (file_save(p->single, next, SIZE)) return COPY_DONE;
    // The copy made just now is of no use, but only if the save itself is sure to be there.
    if (r == FILE_OK && file_load_exact(p->single, next, SIZE, NULL) == FILE_OK && !memcmp(next, old, SIZE)) {
        remove(kept);
        kept[0] = 0;
    }
    return COPY_NOT_WRITTEN;
}

CopyResult savegames_copy(const SavePaths *p, GameSource from, uint32_t crc, int file, char *kept) {
    uint8_t *mem = malloc(3 * SIZE);
    kept[0] = 0;
    if (!mem) return COPY_NOT_WRITTEN;
    CopyResult r = copy(p, from == GAME_GROUP ? p->group : p->own, crc, file, kept, mem, mem + SIZE, mem + 2 * SIZE);
    free(mem);
    return r;
}
