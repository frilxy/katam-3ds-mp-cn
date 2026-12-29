// Is there a newer release on GitHub? Here only what needs no network: the console asks (console/update_ctr.c), once
// after the start, in the background, and only the main menu tells.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// What GitHub says about the latest release; its "tag_name" is "v" and the version.
#define UPDATE_URL "https://api.github.com/repos/nyannurs/katam-3ds-mp/releases/latest"
#define UPDATE_ANSWER_MAX 4096 // the tag stands in the first 2 KB; the rest is not read

bool update_version(const char *text, int out[3]); // "0.12.5" or "v0.12.5", nothing after it. False: not a version
bool update_latest(const char *answer, int out[3]); // from GitHub's answer. False: none in it
bool update_newer(const int own[3], const int latest[3]);
// The line for the main menu, "" if `answer` names no version newer than `own`. A test build (own "0") is never told.
void update_text(const char *own, const char *answer, char *out, size_t size);
