// Which of two online saves goes on from the other? See ../ONLINE_SAVES.md.
//
// Every online save has a small text file next to it, with .info instead of .sav.
// Dates are never used: the clocks of two consoles can differ.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SAVEINFO_BEFORE 32
#define SAVEINFO_TEXT 700
#define SAVEINFO_KEPT_MAX 999

typedef struct {
    bool ok;        // false: nothing is known about the save
    uint32_t crc;   // of the save this belongs to
    uint32_t game;  // the session it was made in, see START in docs/PROTOCOL.md. 0 = not known
    uint32_t frame; // the confirmed frame of that session
    uint32_t refused; // a shared save the player did not want to continue; 0 = none
    uint32_t played;  // counts the online sessions of this console: the higher one was played last. 0 = not known
    int befores;
    uint32_t before[SAVEINFO_BEFORE]; // the saves its sessions began with, newest first
    char names[64]; // who played, "Ann, Ben and Cleo"
} SaveInfo;

typedef enum {
    SAVE_SAME,
    SAVE_OWN_NEWER,
    SAVE_SHARED_NEWER,
    SAVE_UNKNOWN, // neither is known to go on from the other
} SaveOrder;

uint32_t saveinfo_crc(const void *data, size_t len); // as in zlib
size_t saveinfo_format(const SaveInfo *i, char out[SAVEINFO_TEXT]);
void saveinfo_parse(SaveInfo *i, const char *text, size_t len); // ok = false if anything is wrong with it
void saveinfo_names(char *out, size_t size, const char *const tag[], int count);

// For a session that begins with the save `base`. from: what is known about that save. crc and frame
// are filled in with each write.
void saveinfo_begin(SaveInfo *i, const SaveInfo *from, uint32_t base, uint32_t game, const char *names);
// minutes: how much longer the newer one was played, or -1 if that is not known.
SaveOrder saveinfo_compare(uint32_t own_crc, const SaveInfo *own, uint32_t shared_crc, const SaveInfo *shared, int *minutes);

// Files. path ends in .sav.
bool saveinfo_load(const char *path, uint32_t crc, SaveInfo *i); // false, and i->ok = false: missing, damaged, or for another save
bool saveinfo_store(const char *path, const SaveInfo *i);
bool saveinfo_read(const char *path, SaveInfo *i); // the same, whatever save it belongs to
// A second copy under the first free name of <path without .sav>-kept-N.sav. i may be NULL.
// made (SAVEINFO_PATH, may be NULL): that name, "" if there is none.
#define SAVEINFO_PATH 128
bool saveinfo_keep(const char *path, const void *save, size_t len, const SaveInfo *i, char *made);

// The saves of one online session. begun and info belong to saveinfo_write().
typedef struct {
    uint32_t base, game;
    uint32_t refused;  // a shared save that lay there and was not chosen; 0 = none
    const char *other; // the online save that this session does not write, or NULL
    char names[64];
    bool begun;
    SaveInfo info;
} SaveSession;

// Writes a save with its .info. A save that lies there from an earlier session is kept first, unless this
// session began with it. False: nothing is lost, and it can be called again.
bool saveinfo_write(SaveSession *s, const char *path, const void *save, size_t len, uint32_t frame);

// Makes the shared save the own one. The own one is kept first. After a failure or a power cut at
// any point both are still there.
bool saveinfo_adopt(const char *own_path, const void *own, const SaveInfo *own_info, const void *shared,
                    const SaveInfo *shared_info, size_t len);
