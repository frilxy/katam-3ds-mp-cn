// The list of saves on this console. One save is one game: a cartridge image with the game in its first file, and what
// the list says about it (name, when and by whom it was played) in a part of the image that the game never uses, so
// that both are written at once. See ../SAVES.md.
//
// Everything that takes a `dir` reads or writes files, so it belongs on the writer's thread.
#pragma once
#include "../../port/core/katam_save.h"
#include "files.h"
#include <stdint.h>

#define SAVE_NAME_MAX 16
#define SAVE_WHO_MAX 64
#define SAVES_MAX 200

typedef struct {
    int id;            // the number in its file name, never used twice; 0 = not a save
    uint32_t order;    // the higher one was played later. Clocks can be wrong, so dates do not decide
    uint32_t origin;   // where it came from, see savelist_look(); 0 = made here
    int64_t when;      // last written, seconds since 1970 by the console's clock, 0 = not known
    char name[SAVE_NAME_MAX + 1];
    char who[SAVE_WHO_MAX]; // "Ann, Ben and Cleo", "" = one player
    bool damaged;      // it stays on the card, but cannot be played
    uint8_t percent, chests, shards;
    uint8_t treasures[KATAM_SAVE_TREASURES]; // for the collection room
} SaveEntry;

typedef struct {
    bool unreadable; // the card did not answer: the list may lack saves, and nothing new can be made
    bool incomplete; // a save could not be put into the list, because the card is full or locked. Nothing is lost: next time
    int count;       // the one played last comes first
    int next_id;
    uint32_t next_order;
    SaveEntry entry[SAVES_MAX];
} SaveList;

// Saves of earlier versions, which are only read. Each ends in .sav. NULL = none.
typedef struct {
    const char *single, *hosted, *joined;
} OldSaves;

typedef enum { SAVE_DONE, SAVE_NOT_READ, SAVE_NOT_WRITTEN, SAVE_IS_DAMAGED } SaveResult; // unless it is SAVE_DONE, nothing has changed

// The whole list. Before that: every file in use of the old saves that is not in the list yet becomes a save, and so
// does a second or third game that was begun inside a save.
void savelist_look(const char *dir, const OldSaves *old, SaveList *l);
int savelist_find(const SaveList *l, int id); // its place, or -1
bool savelist_name_ok(const char *name, const char **why);
void savelist_new(const SaveList *l, SaveEntry *e); // a save that is not on the card yet: "Save 3"

// The image for the game, without what the list says about it. e->id must be in the list.
SaveResult savelist_load(const char *dir, int id, uint8_t image[KATAM_SAVE_SIZE]);
// Writes the image under e->id, with e's name, order, when, who and origin. The old one or the new one is there at any time.
bool savelist_write(const char *dir, const SaveEntry *e, const uint8_t image[KATAM_SAVE_SIZE]);
SaveResult savelist_rename(const char *dir, int id, const char *name);
SaveResult savelist_copy(const char *dir, const SaveList *l, int id, SaveEntry *made);
bool savelist_delete(const char *dir, int id); // it goes to the folder "deleted" and stays there

// What an online game begins with: nothing damaged in it, and the tutorial, which a session leaves out, done.
// A blank image (all 0xFF) is a new game. False: it cannot be used.
bool save_for_session(uint8_t image[KATAM_SAVE_SIZE]);
bool save_has_game(const uint8_t image[KATAM_SAVE_SIZE]); // false: blank, prepared by the game or erased in it
// Is this what save_for_session() makes? For a save that came over the network: every console asks this about the
// same bytes. buf: KATAM_SAVE_SIZE bytes to work in.
bool save_is_ready(const uint8_t *save, size_t len, uint8_t *buf);

uint32_t save_crc(const void *data, size_t len); // as in zlib
void save_names(char *out, size_t size, const char *const tag[], int count); // "Ann, Ben and Cleo"
