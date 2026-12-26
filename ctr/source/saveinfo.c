#include "saveinfo.h"
#include "files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_LEN 128

uint32_t saveinfo_crc(const void *data, size_t len) {
    static uint32_t half[16]; // four bits at a time
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFF;
    if (!half[1])
        for (uint32_t i = 16; i-- > 0;) { // [1] last, so that a second thread never sees half a table
            uint32_t v = i;
            for (int b = 0; b < 4; b++) v = v >> 1 ^ (v & 1 ? 0xEDB88320 : 0);
            __atomic_store_n(&half[i], v, __ATOMIC_RELEASE);
        }
    while (len--) {
        c ^= *p++;
        c = c >> 4 ^ half[c & 15];
        c = c >> 4 ^ half[c & 15];
    }
    return ~c;
}

size_t saveinfo_format(const SaveInfo *i, char out[SAVEINFO_TEXT]) {
    int n = snprintf(out, SAVEINFO_TEXT, "crc=%08lx\ngame=%08lx\nframe=%lu\nrefused=%08lx\nnames=%s\nbefore=", (unsigned long)i->crc,
                     (unsigned long)i->game, (unsigned long)i->frame, (unsigned long)i->refused, i->names);
    for (int b = 0; b < i->befores; b++) n += snprintf(out + n, SAVEINFO_TEXT - (size_t)n, "%s%08lx", b ? " " : "", (unsigned long)i->before[b]);
    n += snprintf(out + n, SAVEINFO_TEXT - (size_t)n, "\nend\n"); // half a file has none
    return (size_t)n;
}

static bool number(const char **at, int base, uint32_t *out) {
    char *end;
    if ((**at < '0' || **at > '9') && (**at < 'a' || **at > 'f')) return false;
    unsigned long long v = strtoull(*at, &end, base);
    if (end == *at || v > UINT32_MAX) return false;
    *out = (uint32_t)v, *at = end;
    return true;
}

static bool field(const char **at, const char *name, int base, uint32_t *out) {
    size_t n = strlen(name);
    if (strncmp(*at, name, n)) return false;
    *at += n;
    return number(at, base, out) && *(*at)++ == '\n';
}

static bool parse(SaveInfo *i, const char *at) {
    if (!field(&at, "crc=", 16, &i->crc) || !field(&at, "game=", 16, &i->game) || !field(&at, "frame=", 10, &i->frame) ||
        !field(&at, "refused=", 16, &i->refused) || strncmp(at, "names=", 6))
        return false;
    at += 6;
    size_t n = strcspn(at, "\n");
    if (n >= sizeof i->names) return false;
    for (size_t c = 0; c < n; c++)
        if (at[c] < ' ' || at[c] > '~') return false;
    memcpy(i->names, at, n);
    at += n;
    if (strncmp(at, "\nbefore=", 8)) return false;
    at += 8;
    while (*at != '\n') {
        if (i->befores == SAVEINFO_BEFORE || !number(&at, 16, &i->before[i->befores++])) return false;
        if (*at == ' ') at++;
        else if (*at != '\n') return false;
    }
    return !strcmp(at, "\nend\n");
}

void saveinfo_parse(SaveInfo *i, const char *text, size_t len) {
    char s[SAVEINFO_TEXT + 1];
    *i = (SaveInfo){0};
    if (len > SAVEINFO_TEXT || memchr(text, 0, len)) return;
    memcpy(s, text, len);
    s[len] = 0;
    SaveInfo got = {0};
    if (!parse(&got, s)) return;
    got.ok = true;
    *i = got;
}

void saveinfo_names(char *out, size_t size, const char *const tag[], int count) {
    int left = 0, n = 0;
    out[0] = 0;
    for (int i = 0; i < count; i++) left += tag[i] && tag[i][0];
    for (int i = 0; i < count && (size_t)n < size; i++) {
        if (!tag[i] || !tag[i][0]) continue;
        left--;
        n += snprintf(out + n, size - (size_t)n, "%s%s", tag[i], left > 1 ? ", " : left == 1 ? " and " : "");
    }
}

void saveinfo_begin(SaveInfo *i, const SaveInfo *from, uint32_t base, uint32_t game, const char *names) {
    SaveInfo next = {.ok = true, .game = game, .befores = 1, .before = {base}};
    if (from && from->ok && from->crc == base) {
        next.refused = from->refused;
        for (int b = 0; b < from->befores && next.befores < SAVEINFO_BEFORE; b++) next.before[next.befores++] = from->before[b];
    }
    snprintf(next.names, sizeof next.names, "%s", names);
    *i = next;
}

static bool grew_from(const SaveInfo *i, uint32_t crc) {
    for (int b = 0; i->ok && b < i->befores; b++)
        if (i->before[b] == crc) return true;
    return false;
}

SaveOrder saveinfo_compare(uint32_t own_crc, const SaveInfo *own, uint32_t shared_crc, const SaveInfo *shared, int *minutes) {
    *minutes = -1;
    if (own_crc == shared_crc) return SAVE_SAME;
    if (own->ok && shared->ok && own->game && own->game == shared->game && own->frame != shared->frame) {
        bool more = shared->frame > own->frame;
        *minutes = (int)((more ? shared->frame - own->frame : own->frame - shared->frame) / 3600);
        return more ? SAVE_SHARED_NEWER : SAVE_OWN_NEWER;
    }
    bool on = grew_from(shared, own_crc), back = grew_from(own, shared_crc);
    return on == back ? SAVE_UNKNOWN : on ? SAVE_SHARED_NEWER : SAVE_OWN_NEWER;
}

// --- Files --------------------------------------------------------------------

static bool with_end(char out[PATH_LEN], const char *path, const char *end) { // in place of .sav
    int n = (int)strlen(path) - 4;
    return n > 0 && !strcmp(path + n, ".sav") && snprintf(out, PATH_LEN, "%.*s%s", n, path, end) < PATH_LEN;
}

bool saveinfo_load(const char *path, uint32_t crc, SaveInfo *i) {
    char p[PATH_LEN], text[SAVEINFO_TEXT];
    size_t len;
    *i = (SaveInfo){0};
    if (!with_end(p, path, ".info") || file_load(p, text, sizeof text, &len) != FILE_OK) return false;
    saveinfo_parse(i, text, len);
    if (i->crc != crc) *i = (SaveInfo){0};
    return i->ok;
}

bool saveinfo_store(const char *path, const SaveInfo *i) {
    char p[PATH_LEN], text[SAVEINFO_TEXT];
    return with_end(p, path, ".info") && file_save(p, text, saveinfo_format(i, text));
}

bool saveinfo_keep(const char *path, const void *save, size_t len, const SaveInfo *i) {
    char to[PATH_LEN], end[24], one;
    size_t n;
    for (int k = 1; k <= SAVEINFO_KEPT_MAX; k++) {
        snprintf(end, sizeof end, "-kept-%d.sav", k);
        if (!with_end(to, path, end)) return false;
        FileResult r = file_load(to, &one, 1, &n);
        if (r == FILE_IO_ERROR) return false;
        if (r != FILE_MISSING) continue;
        return file_save(to, save, len) && (!i->ok || saveinfo_store(to, i));
    }
    return false;
}

static bool begin(SaveSession *s, const char *path, size_t len) {
    SaveInfo from = {0};
    uint8_t *old = malloc(len);
    size_t n;
    if (!old) return false;
    FileResult r = file_load(path, old, len, &n);
    bool ok = r != FILE_IO_ERROR;
    if (r == FILE_OK) {
        uint32_t crc = saveinfo_crc(old, n);
        saveinfo_load(path, crc, &from);
        if (crc != s->base) ok = saveinfo_keep(path, old, n, &from);
    }
    free(old);
    if (ok) saveinfo_begin(&s->info, &from, s->base, s->game, s->names);
    return ok;
}

bool saveinfo_write(SaveSession *s, const char *path, const void *save, size_t len, uint32_t frame) {
    if (!s->begun && !(s->begun = begin(s, path, len))) return false;
    if (!file_save(path, save, len)) return false;
    s->info.crc = saveinfo_crc(save, len);
    s->info.frame = frame;
    saveinfo_store(path, &s->info); // without it only the question which save is newer has no answer
    return true;
}

bool saveinfo_adopt(const char *own_path, const void *own, const SaveInfo *own_info, const void *shared,
                    const SaveInfo *shared_info, size_t len) {
    if (own && !saveinfo_keep(own_path, own, len, own_info)) return false;
    if (!file_save(own_path, shared, len)) return false;
    // Without it the save is only of unknown origin, so this is no reason to stop.
    if (shared_info->ok) saveinfo_store(own_path, shared_info);
    return true;
}
