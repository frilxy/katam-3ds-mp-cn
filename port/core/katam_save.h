// The game's save memory from outside: no game header, no allocation, any bytes are safe as input.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KATAM_SAVE_SIZE 0x8000
#define KATAM_SAVE_USED 4752 // the game never reads or writes what comes after

typedef struct {
    bool used;       // holds progress. The game shows a file without any as 0 percent
    bool valid;      // at least one of its two copies is sound. If not, the game erases this file and only this one
    uint8_t percent; // the number of the game's file select. 0 unless valid
} KatamSaveFile;

typedef enum {
    KATAM_SAVE_OK,    // at least one file is valid
    KATAM_SAVE_BLANK, // a new cartridge: nothing but 0xFF, or nothing but 0x00, where the game keeps its files
    KATAM_SAVE_BAD,   // no file is valid, and there is something else in it
} KatamSaveKind;

// last: the file that the game's cursor and an online game begin with, 0 to 2; -1 if the image does not say.
// The game never changes that number itself, so in a save of single play it is 0.
KatamSaveKind katam_save_files(const uint8_t image[KATAM_SAVE_SIZE], KatamSaveFile out[3], int *last);

// What a file has collected: opened chests and shards of the mirror. Both 0 if the file is not valid.
#define KATAM_CHESTS 84 // the number that the game's own percentage counts with
#define KATAM_SHARDS 8
void katam_save_found(const uint8_t image[KATAM_SAVE_SIZE], int file, int *chests, int *shards);

// All that a file has unlocked, as the game keeps it in gTreasures. All 0 if the file is not valid.
#define KATAM_SAVE_TREASURES 36
void katam_save_treasures(const uint8_t image[KATAM_SAVE_SIZE], int file, uint8_t out[KATAM_SAVE_TREASURES]);

// Copies all progress of a file and makes dst_file the last one. Nothing else belongs to a file, and
// nothing outside it depends on it. Every other byte of dst stays. A blank dst is formatted first, as the game does.
// False, and dst unchanged: src file not used or not valid, dst BAD, or a number out of range.
bool katam_save_copy_file(uint8_t dst[KATAM_SAVE_SIZE], int dst_file, const uint8_t src[KATAM_SAVE_SIZE], int src_file);

// The one file (0 to 2) whose progress differs, -1 if none or more than one does. A file that is not valid
// counts as empty, so what the game formats or repairs at its start is no change.
int katam_save_changed(const uint8_t before[KATAM_SAVE_SIZE], const uint8_t after[KATAM_SAVE_SIZE]);

// Must run before the game starts from an image that may be damaged: it does the game's own repair. Left to
// itself the game first shows a message and waits for a button in a loop that never ends in this port.
// A bad first copy is replaced by the second; a part without a sound copy is emptied, and so is a blank image.
// Returns the files that were emptied, one bit each: 0 if nothing is lost. Always 0 for a blank image.
unsigned katam_save_repair(uint8_t image[KATAM_SAVE_SIZE]);

// For the image that an online game begins with, never for a player's own save. A session skips the tutorial, and what is
// to be had there cannot be had later, so its file would end at 99 percent. This writes into the last file what the game
// writes when the tutorial is played to its end. A file that has all of it stays as it is, byte for byte.
// A blank image is formatted first. Call katam_save_repair() before. False, and nothing changed: the image does not
// say which file is the last one, or that file is damaged.
bool katam_save_finish_tutorial(uint8_t image[KATAM_SAVE_SIZE]);
