#include "savelist.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define SIZE KATAM_SAVE_SIZE
#define PATH_LEN 120 // files.c adds an ending

enum { INFO_AT = 0x4000, ID_MAX = 9999, TAKEN_MAX = 255 };

uint32_t save_crc(const void *data, size_t len) {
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

void save_names(char *out, size_t size, const char *const tag[], int count) {
    int left = 0, n = 0;
    out[0] = 0;
    for (int i = 0; i < count; i++) left += tag[i] && tag[i][0];
    for (int i = 0; i < count && (size_t)n < size; i++) {
        if (!tag[i] || !tag[i][0]) continue;
        left--;
        n += snprintf(out + n, size - (size_t)n, "%s%s", tag[i], left > 1 ? ", " : left == 1 ? " and " : "");
    }
}

// --- What a save holds -----------------------------------------------------------------

typedef struct {
    char magic[4];
    uint32_t check; // of all that follows
    uint32_t order, origin;
    int64_t when;
    char name[24], who[SAVE_WHO_MAX];
    uint8_t later[16]; // 0
} Info;
_Static_assert(sizeof(Info) == 128, "part of the file format");

static uint32_t info_check(const Info *i) { return save_crc(&i->order, sizeof *i - offsetof(Info, order)); }

static void info_put(uint8_t *image, const SaveEntry *e) {
    Info i = {.magic = {'K', 'S', 'A', 'V'}, .order = e->order, .origin = e->origin, .when = e->when};
    snprintf(i.name, sizeof i.name, "%s", e->name);
    snprintf(i.who, sizeof i.who, "%s", e->who);
    i.check = info_check(&i);
    memcpy(image + INFO_AT, &i, sizeof i);
}

static void info_get(const uint8_t *info, SaveEntry *e) {
    Info i;
    const char *why;
    memcpy(&i, info, sizeof i);
    snprintf(e->name, sizeof e->name, "Save %d", e->id); // for a file that was put there by hand
    if (memcmp(i.magic, "KSAV", 4) || i.check != info_check(&i)) return;
    i.name[sizeof i.name - 1] = i.who[sizeof i.who - 1] = 0;
    e->order = i.order, e->origin = i.origin, e->when = i.when;
    if (savelist_name_ok(i.name, &why)) memcpy(e->name, i.name, sizeof e->name);
    for (char *c = i.who; *c; c++)
        if (*c < ' ' || *c > '~') *c = '.';
    memcpy(e->who, i.who, sizeof e->who);
}

typedef struct {
    int first;        // the file with the game, -1 = none is in use
    unsigned more;    // others that hold a game, a bit each
    bool lost, usable; // lost: a file is damaged
} Look;

static Look look_at(const uint8_t *image, SaveEntry *e) {
    KatamSaveFile f[3];
    Look k = {.first = -1};
    int last, chests = 0, shards = 0;
    KatamSaveKind kind = katam_save_files(image, f, &last);
    for (int i = 0; i < 3; i++) {
        if (f[i].used && !f[i].valid) k.lost = true;
        else if (f[i].used && k.first < 0) k.first = i;
        else if (f[i].used) k.more |= 1u << i;
    }
    k.usable = kind != KATAM_SAVE_BAD && (k.first >= 0 || !k.lost);
    if (!e) return k;
    if (k.first >= 0) katam_save_found(image, k.first, &chests, &shards);
    e->damaged = !k.usable;
    e->percent = k.first >= 0 ? f[k.first].percent : 0;
    e->chests = (uint8_t)chests, e->shards = (uint8_t)shards;
    katam_save_treasures(image, k.first, e->treasures);
    return k;
}

// A cartridge with this one file, as its first, or a new one.
static void only(uint8_t *out, const uint8_t *from, int file) {
    memset(out, 0xFF, SIZE);
    if (file >= 0) katam_save_copy_file(out, 0, from, file);
}

bool save_for_session(uint8_t image[SIZE]) {
    katam_save_repair(image);
    return katam_save_finish_tutorial(image);
}

bool save_has_game(const uint8_t image[SIZE]) {
    Look k = look_at(image, NULL);
    return k.first >= 0 || k.lost;
}

bool save_is_ready(const uint8_t *save, size_t len, uint8_t *buf) {
    if (len != SIZE) return false;
    memcpy(buf, save, SIZE);
    return save_for_session(buf) && !memcmp(buf, save, SIZE);
}

// --- Names -----------------------------------------------------------------------------

bool savelist_name_ok(const char *name, const char **why) {
    size_t n = strlen(name);
    *why = "";
    if (!n) *why = "Enter a name.";
    else if (n > SAVE_NAME_MAX) *why = "Up to 16 characters.";
    else if (name[0] == ' ' || name[n - 1] == ' ') *why = "No spaces at the start or end.";
    else if (strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.,!?'&+()") != n)
        *why = "Only letters, numbers and - _ . , ! ? ' & + ( )";
    return !**why;
}

static bool name_there(const SaveList *l, const char *name) {
    for (int i = 0; i < l->count; i++)
        if (!strcmp(l->entry[i].name, name)) return true;
    return false;
}

static void name_free(const SaveList *l, const char *wish, char out[SAVE_NAME_MAX + 1]) { // else "wish (2)"
    char base[SAVE_NAME_MAX + 1], end[12] = "";
    snprintf(base, sizeof base, "%s", wish);
    size_t n = strlen(base), open;
    if (n > 4 && base[n - 1] == ')') { // a copy of "wish (2)" is "wish (3)"
        for (open = n - 1; open > 1 && base[open - 1] >= '0' && base[open - 1] <= '9'; open--) {}
        if (open < n - 1 && open > 2 && base[open - 1] == '(' && base[open - 2] == ' ' && name_there(l, wish)) base[open - 2] = 0;
    }
    snprintf(out, SAVE_NAME_MAX + 1, "%s", wish);
    for (int k = 2; name_there(l, out); k++) {
        int room = SAVE_NAME_MAX - snprintf(end, sizeof end, " (%d)", k);
        snprintf(out, SAVE_NAME_MAX + 1, "%.*s", room, base);
        for (n = strlen(out); n && out[n - 1] == ' '; n--) out[n - 1] = 0;
        strcat(out, end);
    }
}

void savelist_new(const SaveList *l, SaveEntry *e) {
    *e = (SaveEntry){.id = l->next_id, .order = l->next_order};
    int k = 1;
    do snprintf(e->name, sizeof e->name, "Save %d", k++);
    while (name_there(l, e->name));
}

int savelist_find(const SaveList *l, int id) {
    for (int i = 0; i < l->count; i++)
        if (l->entry[i].id == id) return i;
    return -1;
}

// --- Files -----------------------------------------------------------------------------

static void path_of(char out[PATH_LEN], const char *dir, int id) { snprintf(out, PATH_LEN, "%s/save-%04d.sav", dir, id); }

static bool exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static SaveResult read_file(const char *dir, int id, uint8_t *raw) {
    char path[PATH_LEN];
    path_of(path, dir, id);
    FileResult r = file_load_exact(path, raw, SIZE, NULL);
    return r == FILE_OK ? SAVE_DONE : r == FILE_BAD_SIZE ? SAVE_IS_DAMAGED : SAVE_NOT_READ;
}

// Only what the list needs, up to our own part, in one piece: each call for the card may have to wait behind a large part of
// the ROM. False: something is not as it should be, so look closer.
static bool read_quick(const char *dir, int id, uint8_t *raw) {
    char path[PATH_LEN];
    struct stat st;
    path_of(path, dir, id);
    int f = open(path, O_RDONLY);
    if (f < 0) return false;
    bool ok = fstat(f, &st) == 0 && st.st_size == SIZE && read(f, raw, INFO_AT + sizeof(Info)) == (ssize_t)(INFO_AT + sizeof(Info));
    close(f);
    return ok;
}

static bool write_new(const char *dir, const SaveEntry *e, uint8_t *raw) { // never over another save
    char path[PATH_LEN];
    path_of(path, dir, e->id);
    if (!e->id || exists(path)) return false;
    mkdir(dir, 0777);
    info_put(raw, e);
    return file_save(path, raw, SIZE);
}

bool savelist_write(const char *dir, const SaveEntry *e, const uint8_t image[SIZE]) {
    char path[PATH_LEN];
    uint8_t *raw = e->id ? malloc(SIZE) : NULL;
    if (!raw) return false;
    memset(raw, 0xFF, SIZE);
    memcpy(raw, image, KATAM_SAVE_USED);
    info_put(raw, e);
    mkdir(dir, 0777);
    path_of(path, dir, e->id);
    bool ok = file_save(path, raw, SIZE);
    free(raw);
    return ok;
}

// A free name in the folder for what leaves the list.
static bool away(const char *dir, int id, char out[PATH_LEN]) {
    snprintf(out, PATH_LEN, "%s/deleted", dir);
    mkdir(out, 0777);
    snprintf(out, PATH_LEN, "%s/deleted/save-%04d.sav", dir, id);
    for (int k = 2; k < 1000 && exists(out); k++) snprintf(out, PATH_LEN, "%s/deleted/save-%04d-%d.sav", dir, id, k);
    return !exists(out);
}

bool savelist_delete(const char *dir, int id) {
    char path[PATH_LEN], to[PATH_LEN], rest[PATH_LEN + 8];
    path_of(path, dir, id);
    if (!exists(path) || !away(dir, id, to)) return false;
    // What an interrupted write has left would come back as this save.
    for (int i = 0; i < 2; i++) {
        snprintf(rest, sizeof rest, "%s%s", path, i ? ".new" : ".bak");
        if (exists(rest) && remove(rest) != 0) return false;
    }
    return rename(path, to) == 0;
}

SaveResult savelist_rename(const char *dir, int id, const char *name) {
    char path[PATH_LEN];
    const char *why;
    SaveEntry e = {.id = id};
    if (!savelist_name_ok(name, &why)) return SAVE_NOT_WRITTEN;
    uint8_t *raw = malloc(SIZE);
    SaveResult r = raw ? read_file(dir, id, raw) : SAVE_NOT_READ;
    if (r == SAVE_DONE) {
        info_get(raw + INFO_AT, &e);
        snprintf(e.name, sizeof e.name, "%s", name);
        info_put(raw, &e);
        path_of(path, dir, id);
        if (!file_save(path, raw, SIZE)) r = SAVE_NOT_WRITTEN;
    }
    free(raw);
    return r;
}

SaveResult savelist_load(const char *dir, int id, uint8_t image[SIZE]) {
    uint8_t *raw = malloc(SIZE);
    SaveResult r = raw ? read_file(dir, id, raw) : SAVE_NOT_READ;
    if (r == SAVE_DONE) {
        Look k = look_at(raw, NULL);
        if (!k.usable) r = SAVE_IS_DAMAGED;
        else if (k.more || k.lost) r = SAVE_NOT_WRITTEN; // savelist_look() could not put these elsewhere yet
        else only(image, raw, k.first);
    }
    free(raw);
    return r;
}

SaveResult savelist_copy(const char *dir, const SaveList *l, int id, SaveEntry *made) {
    int at = savelist_find(l, id);
    uint8_t *mem = malloc(SIZE);
    SaveResult r = !mem || at < 0 ? SAVE_NOT_READ : l->unreadable ? SAVE_NOT_WRITTEN : savelist_load(dir, id, mem);
    if (r == SAVE_DONE) {
        *made = l->entry[at];
        made->id = l->next_id, made->order = l->next_order, made->origin = 0;
        name_free(l, l->entry[at].name, made->name);
        if (!write_new(dir, made, mem)) r = SAVE_NOT_WRITTEN;
    }
    free(mem);
    return r;
}

// --- The list --------------------------------------------------------------------------

static bool add(SaveList *l, const SaveEntry *e) { // the ones played last, if there are too many
    int at = l->count;
    if (at == SAVES_MAX) {
        for (int i = at = 0; i < l->count; i++)
            if (l->entry[i].order < l->entry[at].order) at = i;
        if (e->order < l->entry[at].order) return false;
    } else {
        l->count++;
    }
    l->entry[at] = *e;
    if (e->order >= l->next_order) l->next_order = e->order + 1;
    return true;
}

static bool origin_there(const SaveList *l, uint32_t origin) {
    for (int i = 0; i < l->count; i++)
        if (l->entry[i].origin == origin) return true;
    return false;
}

// The numbers in a folder. False: it cannot be read to its end.
static bool numbers(const char *dir, uint8_t *seen, int *most) {
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return false;
    while (errno = 0, (e = readdir(d)) != NULL) {
        int id = 0, end = 0;
        if (strncasecmp(e->d_name, "save-", 5) || sscanf(e->d_name + 5, "%d%n", &id, &end) != 1 || id < 1 || id > ID_MAX) continue;
        if (id > *most) *most = id;
        // .new or .bak alone: the power went during a write
        const char *rest = e->d_name + 5 + end;
        if (end == 4 && (!strcasecmp(rest, ".sav") || !strcasecmp(rest, ".sav.new") || !strcasecmp(rest, ".sav.bak"))) seen[id >> 3] |= (uint8_t)(1 << (id & 7));
    }
    bool whole = errno == 0 || errno == ENOENT; // the 3DS library may report the end this way
    closedir(d);
    return whole;
}

static bool make(const char *dir, SaveList *l, SaveEntry *e, const uint8_t *from, int file, uint8_t *raw) {
    char wish[SAVE_NAME_MAX + 1];
    memcpy(wish, e->name, sizeof wish);
    name_free(l, wish, e->name);
    e->id = l->next_id;
    only(raw, from, file);
    look_at(raw, e);
    if (!write_new(dir, e, raw)) return false;
    l->next_id = l->next_id < ID_MAX ? l->next_id + 1 : 0;
    add(l, e);
    return true;
}

// More than one game in a save, or a damaged file beside a good one: each game gets its own save, and the whole is kept
// before the damaged file goes. Interrupted at any point it is done again, and nothing appears twice.
static bool divide(const char *dir, SaveList *l, const SaveEntry *e, uint8_t *raw, uint8_t *buf) {
    char kept[PATH_LEN];
    if (read_file(dir, e->id, raw) != SAVE_DONE) return false;
    const Look k = look_at(raw, NULL);
    if (k.lost && !(away(dir, e->id, kept) && file_save(kept, raw, SIZE))) return false;
    for (int i = 0; i < 3; i++) {
        if (!(k.more >> i & 1)) continue;
        only(buf, raw, i);
        const uint32_t what[4] = {save_crc(buf, KATAM_SAVE_USED), (uint32_t)e->id, e->order, (uint32_t)i};
        SaveEntry other = *e;
        other.origin = save_crc(what, sizeof what);
        if (!origin_there(l, other.origin) && !make(dir, l, &other, raw, i, buf)) return false;
    }
    only(buf, raw, k.first);
    return savelist_write(dir, e, buf);
}

// --- Saves of earlier versions ---------------------------------------------------------

typedef struct {
    char magic[4];
    uint32_t check, count, crc[TAKEN_MAX]; // check: of what follows
} Taken; // the games that were put into the list once. Without it a deleted one would come back

static uint32_t taken_check(const Taken *t) { return save_crc(&t->count, sizeof *t - offsetof(Taken, count)); }

static bool taken_load(const char *path, Taken *t) { // false: not known, because of the card
    size_t len;
    FileResult r = file_load(path, t, sizeof *t, &len);
    if (r == FILE_IO_ERROR) return false;
    if (r != FILE_OK || len != sizeof *t || memcmp(t->magic, "KTKN", 4) || t->count > TAKEN_MAX || t->check != taken_check(t)) *t = (Taken){.magic = {'K', 'T', 'K', 'N'}};
    return true;
}

static bool is_taken(const Taken *t, uint32_t crc) {
    for (uint32_t i = 0; i < t->count; i++)
        if (t->crc[i] == crc) return true;
    return false;
}

// The save under this name, or what an interrupted write has left of it. Changes nothing on the card, unlike file_load().
static bool old_read(const char *path, uint8_t *raw, int64_t *when) {
    static const char *const end[] = {"", ".new", ".bak"};
    char p[PATH_LEN + 8];
    snprintf(p, sizeof p, "%s", path);
    const bool there = exists(p);
    for (int i = 0; i < 3; i++) {
        struct stat st;
        if (i && there && i == 1) continue; // it may never have been finished
        snprintf(p, sizeof p, "%s%s", path, end[i]);
        if (stat(p, &st) != 0 || st.st_size != SIZE) continue;
        FILE *f = fopen(p, "rb");
        bool ok = f && fread(raw, 1, SIZE, f) == SIZE;
        if (f) fclose(f);
        *when = st.st_mtime > 0 ? st.st_mtime : 0;
        if (ok) return true;
    }
    return false;
}

static void old_who(const char *path, char *out, size_t size) { // from the .info beside it
    char p[PATH_LEN + 8], text[1024];
    snprintf(p, sizeof p, "%.*s.info", (int)strlen(path) - 4, path);
    FILE *f = fopen(p, "rb");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    text[n] = 0;
    const char *at = strstr(text, "\nnames=");
    if (at) snprintf(out, size, "%.*s", (int)strcspn(at + 7, "\r\n"), at + 7);
}

static void take_over(const char *dir, const OldSaves *old, SaveList *l, uint8_t *raw, uint8_t *buf) {
    char path[PATH_LEN];
    const char *const from[] = {old->single, old->joined, old->hosted}; // the last one gets to the top
    Taken t;
    snprintf(path, sizeof path, "%s/taken", dir);
    if (!taken_load(path, &t)) return;
    bool news = false;
    for (int s = 0; s < 3; s++) {
        SaveEntry e = {0};
        KatamSaveFile f[3];
        int last;
        if (!from[s] || !old_read(from[s], raw, &e.when)) continue;
        katam_save_files(raw, f, &last);
        if (s) old_who(from[s], e.who, sizeof e.who);
        for (int i = 2; i >= 0; i--) { // the first file above the others
            if (!f[i].used || !f[i].valid) continue;
            only(buf, raw, i);
            const uint32_t what[2] = {save_crc(buf, KATAM_SAVE_USED), s ? 9 : (uint32_t)i}; // hosted and joined may be one game
            const uint32_t crc = save_crc(what, sizeof what);
            if (is_taken(&t, crc)) continue;
            if (!origin_there(l, crc)) {
                SaveEntry one = e;
                one.origin = crc, one.order = l->next_order;
                if (s) snprintf(one.name, sizeof one.name, "%s game", s == 1 ? "Joined" : "Hosted");
                else snprintf(one.name, sizeof one.name, "File %d", i + 1);
                if (!make(dir, l, &one, raw, i, buf)) {
                    l->incomplete = true;
                    continue;
                }
            }
            if (t.count == TAKEN_MAX) memmove(t.crc, t.crc + 1, sizeof t.crc - sizeof t.crc[0]), t.count--;
            t.crc[t.count++] = crc;
            news = true;
        }
    }
    if (!news) return;
    t.check = taken_check(&t);
    if (!file_save(path, &t, sizeof t)) l->incomplete = true;
}

static int later(const void *a, const void *b) {
    const SaveEntry *x = a, *y = b;
    return x->order != y->order ? (x->order < y->order ? 1 : -1) : y->id - x->id;
}

void savelist_look(const char *dir, const OldSaves *old, SaveList *l) {
    char path[PATH_LEN];
    int most = 0;
    memset(l, 0, sizeof *l);
    l->next_order = 1, l->unreadable = true;
    uint8_t *raw = malloc(2 * SIZE + ID_MAX / 8 + 1), *buf = raw + SIZE, *seen = buf + SIZE;
    if (!raw) return;
    memset(seen, 0, ID_MAX / 8 + 1);
    mkdir(dir, 0777);
    snprintf(path, sizeof path, "%s/deleted", dir);
    bool whole = numbers(dir, seen, &most);
    uint8_t *gone = calloc(1, ID_MAX / 8 + 1);
    whole = gone && whole && (!exists(path) || numbers(path, gone, &most));
    free(gone);
    int odd[SAVES_MAX], odds = 0;
    for (int id = 1; id <= most; id++) {
        if (!(seen[id >> 3] >> (id & 7) & 1)) continue;
        char main[PATH_LEN];
        path_of(main, dir, id);
        SaveEntry e = {.id = id};
        SaveResult r = SAVE_DONE;
        bool there = true;
        if (!read_quick(dir, id, raw)) there = exists(main), r = read_file(dir, id, raw);
        if (r == SAVE_NOT_READ) {
            if (there || exists(main)) whole = false; // else a first write that was never finished
            continue;
        }
        info_get(raw + INFO_AT, &e);
        if (r == SAVE_IS_DAMAGED) {
            e = (SaveEntry){.id = id, .damaged = true};
            snprintf(e.name, sizeof e.name, "Save %d", id);
            add(l, &e);
            continue;
        }
        Look k = look_at(raw, &e);
        if (add(l, &e) && k.usable && (k.more || k.lost) && odds < SAVES_MAX) odd[odds++] = id;
    }
    l->next_id = most < ID_MAX ? most + 1 : 0;
    l->unreadable = !whole;
    if (whole) {
        for (int i = 0; i < odds; i++) {
            const int at = savelist_find(l, odd[i]);
            if (at < 0) continue;
            const SaveEntry e = l->entry[at];
            if (!divide(dir, l, &e, raw, buf)) l->incomplete = true;
        }
        if (old) take_over(dir, old, l, raw, buf);
    }
    free(raw);
    qsort(l->entry, (size_t)l->count, sizeof l->entry[0], later);
}
