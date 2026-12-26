// Whole small files, written so that losing power at any moment leaves either
// the old contents or the new ones.
//
// The 3DS cannot rename over an existing file (libctru's rename() deletes the
// target first, which leaves a gap). So the order is:
//   1. write and flush  path.new
//   2. rename  path -> path.bak
//   3. rename  path.new -> path
//   4. delete  path.bak
// "path missing, path.bak present" can only mean a cut between 2 and 3, when
// path.new is known to be complete. file_load() and file_save() repair that.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum { FILE_OK, FILE_MISSING, FILE_BAD_SIZE, FILE_IO_ERROR } FileResult;

bool file_save(const char *path, const void *data, size_t len);
// Reads the file into buf. FILE_MISSING only if the folder can be read and does not hold it, so never
// for a card that was taken out. FILE_BAD_SIZE if it is longer than cap.
FileResult file_load(const char *path, void *buf, size_t cap, size_t *len);
bool file_set_aside(const char *path); // rename to path.bad, replacing an older one
// For a file that has exactly `size` bytes. If it is missing or has another size, a .bak or .new of that size
// takes its place: the very first save has nothing but its .new when the power goes just before the end.
// FILE_BAD_SIZE: neither is there, and the file stays as it is. *aside (may be NULL): the wrong one is .bad now.
FileResult file_load_exact(const char *path, void *buf, size_t size, bool *aside);

#ifdef FILES_FAULT
extern int files_fault_after; // tests: stop dead at this step, as a power cut would. 0 = never
#endif
