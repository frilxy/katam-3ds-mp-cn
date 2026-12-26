#include "files.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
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

// Sure to be absent. A card that was taken out or cannot be read also makes stat() and fopen()
// fail, partly with the same error: the folder has to be readable to its end, without the file in it.
static bool absent(const char *path) {
    char dir[PATH_LEN];
    struct stat st;
    const char *name = strrchr(path, '/');
    if (stat(path, &st) == 0 || errno != ENOENT) return false;
    if (!name) snprintf(dir, sizeof dir, "."), name = path;
    else snprintf(dir, sizeof dir, "%.*s", name == path ? 1 : (int)(name - path), path), name++;
    DIR *d = opendir(dir);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while (errno = 0, !found && (e = readdir(d)) != NULL) found = strcasecmp(e->d_name, name) == 0;
    bool whole = errno == 0 || errno == ENOENT; // the 3DS library may report the end this way
    closedir(d);
    return whole && !found;
}

static bool with_suffix(char out[PATH_LEN], const char *path, const char *suffix) {
    return snprintf(out, PATH_LEN, "%s%s", path, suffix) < PATH_LEN;
}

static void repair(const char *path, const char *fresh, const char *bak) {
    if (!exists(bak) || !absent(path)) return; // rename() would delete what is at path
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
    if (!f) return absent(path) && absent(bak) ? FILE_MISSING : FILE_IO_ERROR;
    size_t n = fread(buf, 1, cap, f);
    FileResult r = ferror(f) ? FILE_IO_ERROR : n == cap && fgetc(f) != EOF ? FILE_BAD_SIZE : FILE_OK;
    fclose(f);
    if (r == FILE_OK) *len = n;
    return r;
}

static bool has_size(const char *path, size_t size) {
    struct stat st;
    return stat(path, &st) == 0 && (size_t)st.st_size == size;
}

FileResult file_load_exact(const char *path, void *buf, size_t size, bool *aside) {
    char fresh[PATH_LEN], bak[PATH_LEN];
    size_t len;
    if (aside) *aside = false;
    FileResult r = file_load(path, buf, size, &len);
    if (r == FILE_OK && len != size) r = FILE_BAD_SIZE;
    if (r == FILE_OK || r == FILE_IO_ERROR) return r;
    if (!with_suffix(fresh, path, ".new") || !with_suffix(bak, path, ".bak")) return FILE_IO_ERROR;
    const char *good = has_size(bak, size) ? bak : has_size(fresh, size) ? fresh : NULL;
    if (!good) return r;
    if (good == bak && exists(fresh)) remove(fresh); // else repair() would prefer it after a cut
    if (step()) return FILE_IO_ERROR;
    if (r == FILE_BAD_SIZE) {
        if (!file_set_aside(path)) return FILE_IO_ERROR;
        if (aside) *aside = true;
    }
    if (step()) return FILE_IO_ERROR;
    if (rename(good, path) != 0) return FILE_IO_ERROR;
    r = file_load(path, buf, size, &len);
    return r == FILE_OK && len != size ? FILE_IO_ERROR : r;
}

bool file_set_aside(const char *path) {
    char bad[PATH_LEN];
    if (!with_suffix(bad, path, ".bad")) return false;
    remove(bad);
    return rename(path, bad) == 0;
}
