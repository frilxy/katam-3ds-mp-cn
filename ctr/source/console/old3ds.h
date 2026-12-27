// For the test on an Old 3DS: a log of every step on the SD card, and a page that needs nothing but the system.
// The log is /3ds/katam/old3ds.txt, that of the run before old3ds-before.txt. Each line is on the card before the
// call returns, so the last one tells where the program froze. On a New 3DS none of this is ever called.
#pragma once
#include <3ds.h>

void old3ds_begin(void); // first of all. Console, system, memory, clock
void old3ds_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void old3ds_step(const char *what); // before something that could fail or freeze
void old3ds_done(void);             // after it: how long it took, and the memory that is free now
void old3ds_end(const char *how);   // the program is about to end

// The top screen with the system's own letters, for when there are no pages yet. Until START or the end of the program.
void old3ds_plain_page(const char *code, const char *text, const char *file); // file: to be sent, in /3ds/katam

// Reads the beginning of the file, in pieces of 64 KB and of 1 MB, for not more than three seconds each. to: 4 MB.
void old3ds_card_speed(const char *path, void *to);

// One refresh of the game. Every ten seconds a line about them goes into the log, from the writer's thread.
void old3ds_play(unsigned frames, unsigned refreshes, bool drawn, float cpu_ms, float gpu_ms, unsigned gaps, const char *picture);
void old3ds_play_begin(void);

#ifdef AUTOTEST
bool old3ds_pretend(const char *code); // true if /3ds/katam/fail.txt names this failure
#else
static inline bool old3ds_pretend(const char *code) { (void)code; return false; }
#endif
