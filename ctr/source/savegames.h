// The three saves of a console: single player, the online save it shares as player 1, and the progress of
// games that somebody else shared. What is in them, which one an online game starts with, and the copy from
// an online save to a file of the single player save. See ../ONLINE_SAVES.md.
//
// Everything here reads or writes files, so it belongs on the writer's thread.
#pragma once
#include "../../port/core/katam_save.h"
#include "files.h"
#include "saveinfo.h"

typedef enum { GAME_OWN, GAME_GROUP, GAME_SINGLE, GAME_NEW } GameSource;

typedef struct {
    const char *own, *group, *single; // each ends in .sav
} SavePaths;

typedef struct {
    bool there;      // it can be read and holds a game
    bool damaged;    // there is a save, but nothing in it can be used
    bool unreadable; // the card did not answer: nothing is known
    KatamSaveFile file[3];
    int file_now; // online: the one that goes on
    uint32_t begins; // online: the checksum of what a session would begin with, see savegames_host()
    uint32_t crc;
    SaveInfo info; // online only
} SaveLook;

typedef struct {
    SaveLook own, group, single;
    SaveOrder order;  // of own and group, if both are there
    bool refused;     // the player has already decided against this group save
    int last;         // the online save played last: GAME_OWN or GAME_GROUP, -1 = there is none
} Saves;

void savegames_look(const SavePaths *p, Saves *s);

// Before the game starts from a save: with a damaged part it would wait forever for a button. If a file is lost by
// this, the save is kept under another name first, and news says it. False: that failed, do not go on.
bool savegames_repair(const char *path, uint8_t save[KATAM_SAVE_SIZE], char *news, size_t size);

// The save for an online game that this console starts, KATAM_SAVE_SIZE bytes into out. file: of the single
// player save, which is only read. NULL if it worked, else what is wrong; then no save has changed.
// refused: for SaveSession.
const char *savegames_host(const SavePaths *p, GameSource from, int file, uint8_t *out, uint32_t *refused);

// Is this what savegames_host() makes, so that the game can start from it as it is? For a save that came over the
// network: every console asks this about the same bytes. buf: KATAM_SAVE_SIZE bytes to work in.
bool savegames_ready(const uint8_t *save, size_t len, uint8_t *buf);

typedef enum { COPY_DONE, COPY_NO_SOURCE, COPY_UNREADABLE, COPY_DAMAGED, COPY_NOT_KEPT, COPY_NOT_WRITTEN } CopyResult;
// Puts the game of an online save (GAME_OWN or GAME_GROUP, with this crc) into a file of the single player save.
// The old one is kept first: kept (SAVEINFO_PATH) is its new name, "" if there was none. Unless the result is
// COPY_DONE, the single player save is as it was.
CopyResult savegames_copy(const SavePaths *p, GameSource from, uint32_t crc, int file, char *kept);
