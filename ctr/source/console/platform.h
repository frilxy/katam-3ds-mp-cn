// Console services: model check, HOME and sleep, network, keyboard, SD writes.
#pragma once
#include "../savelist.h"
#include <3ds.h>

float platform_l2_test(void); // ns per cache line from a block that fits only the L2 cache; far lower when that is on
bool platform_is_new3ds(void);
u64 platform_ms(void); // steady clock for the network code; never enters the simulation

// HOME and sleep. While online, sleep is refused (a closed lid keeps playing)
// and during an online game HOME is off, because a suspended console cannot
// send inputs. If the system suspends or closes the program anyway, the session
// is left at once so the others can carry on.
void platform_hooks_init(void);
void platform_hooks_exit(void);
void platform_set_online(bool session);
bool platform_resumed(void); // true once after a suspend or sleep
bool platform_cut_off(void); // true once if a session had to be left that way

// The network has three users: a multiplayer session, the debug link and the check for a newer version.
enum { NET_FOR_SESSION = 1, NET_FOR_LINK = 2, NET_FOR_UPDATE = 4 };
const char *network_up(unsigned user); // NULL, or a readable reason. Call before nif_connect() or link_start()
void network_down(unsigned user);
bool network_used(unsigned user);

// The system keyboard. False if cancelled. size counts the terminator.
bool ask_server(char *out, size_t size, const char *current);
bool ask_nametag(char *out, size_t size, const char *current);
bool ask_save_name(char *out, size_t size, const char *current);

// Saves are written by a separate thread, so a slow card never costs a frame.
bool writer_init(void);
void writer_exit(void); // finishes what is queued
bool writer_submit(const char *path, const void *data, size_t len); // copied; false while busy or while a failure was not asked about
bool writer_submit_save(const char *dir, const SaveEntry *e, const void *data); // savelist_write() with a copy of both; a failure is that of `dir`
bool writer_run(void (*work)(void *), void *arg); // several files, or reading: on the same thread. False while busy
void writer_flush(void); // waits: only where no picture is shown any more
bool writer_idle(void);
const char *writer_failed(void); // the path of a write that failed, once; else NULL
