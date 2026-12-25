#include "files.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH_LEN 128

#ifdef FILES_FAULT
int files_fault_after;
static bool step(void) { return files_fault_after != 0 && --files_fault_after == 0; }
#else
static bool step(void) { return false; }
#endif

static bool exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static bool with_suffix(char out[PATH_LEN], const char *path, const char *suffix) {
    return snprintf(out, PATH_LEN, "%s%s", path, suffix) < PATH_LEN;
}

static void repair(const char *path, const char *fresh, const char *bak) {
    if (exists(path) || !exists(bak)) return;
    if (!exists(fresh) || rename(fresh, path) != 0) rename(bak, path);
}

bool file_save(const char *path, const void *data, size_t len) {
    char fresh[PATH_LEN], bak[PATH_LEN];
    if (!with_suffix(fresh, path, ".new") || !with_suffix(bak, path, ".bak")) return false;
    repair(path, fresh, bak);
    if (exists(bak)) remove(bak);
    if (step()) return false;

    FILE *f = fopen(fresh, "wb");
    if (!f) return false;
    size_t first = len / 2;
    bool ok = fwrite(data, 1, first, f) == first;
    if (step()) { // half a file
        fclose(f);
        return false;
    }
    ok = ok && fwrite((const char *)data + first, 1, len - first, f) == len - first;
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    struct stat st;
    if (!ok || stat(fresh, &st) != 0 || (size_t)st.st_size != len) {
        remove(fresh); // a full card: the old file is untouched
        return false;
    }
    if (step()) return false;
    if (exists(path) && rename(path, bak) != 0) return false;
    if (step()) return false;
    if (rename(fresh, path) != 0) {
        repair(path, fresh, bak);
        return false;
    }
    if (step()) return false;
    if (exists(bak)) remove(bak);
    return true;
}

FileResult file_load(const char *path, void *buf, size_t cap, size_t *len) {
    char fresh[PATH_LEN], bak[PATH_LEN];
    *len = 0;
    if (!with_suffix(fresh, path, ".new") || !with_suffix(bak, path, ".bak")) return FILE_IO_ERROR;
    repair(path, fresh, bak);
    FILE *f = fopen(path, "rb");
    if (!f) return errno == ENOENT ? FILE_MISSING : FILE_IO_ERROR;
    size_t n = fread(buf, 1, cap, f);
    FileResult r = ferror(f) ? FILE_IO_ERROR : n == cap && fgetc(f) != EOF ? FILE_BAD_SIZE : FILE_OK;
    fclose(f);
    if (r == FILE_OK) *len = n;
    return r;
}

bool file_set_aside(const char *path) {
    char bad[PATH_LEN];
    if (!with_suffix(bad, path, ".bad")) return false;
    remove(bad);
    return rename(path, bad) == 0;
}
