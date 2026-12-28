// Compiled in front of the files that write (-include): the power goes, or the card is full, before the n-th change on the card.
#pragma once
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
extern int cut_after;      // 0 = never
extern bool cut_only_full; // from then on every change fails, instead of the process ending
static inline bool cut_now(void) {
    if (cut_after <= 0 || --cut_after) return false;
    if (cut_only_full) return cut_after = 1, true;
    _exit(9);
}
static inline int cut_rename(const char *a, const char *b) { return cut_now() ? -1 : rename(a, b); }
static inline int cut_remove(const char *a) { return cut_now() ? -1 : remove(a); }
static inline int cut_mkdir(const char *p, mode_t m) { return cut_now() ? -1 : mkdir(p, m); }
static inline FILE *cut_fopen(const char *p, const char *m) { return m[0] == 'w' && cut_now() ? NULL : fopen(p, m); }
static inline size_t cut_fwrite(const void *d, size_t s, size_t n, FILE *f) {
    if (cut_after == 1) fwrite(d, s, n / 3, f), fflush(f); // a third of it got there
    return cut_now() ? n / 3 : fwrite(d, s, n, f);
}
#ifndef CUT_TEST
#define rename cut_rename
#define remove cut_remove
#define mkdir cut_mkdir
#define fopen cut_fopen
#define fwrite cut_fwrite
#endif
