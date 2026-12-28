// Does the kernel still count memory of this program after it has ended? Three lines for each run in
// sdmc:/3ds/katam/memory.txt: at the start, at the end before the GBA's memory map is taken down, and after it.
// "gap" is what the kernel has counted against the limit (RESLIMIT_COMMIT) minus what is really in use in the
// APPLICATION region. A larger gap at the start than after a restart of the console was left by earlier programs.
#pragma once

void memlog_begin(void); // first of all in main(): the last line has to come after gbamap_exit()
void memlog_start(const char *version); // once the folder is there
void memlog_end(void);   // last of all in main()
