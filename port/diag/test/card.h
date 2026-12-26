/* Included before every source of test_card: writes go through a card that can be full, and each thread
 * has its own clock (test_card.c). */
#include <stdio.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
ssize_t card_write(int fd, const void *p, size_t n);
int card_space(const char *path, struct statvfs *s);
int card_clock(clockid_t id, struct timespec *t);
#define write card_write
#define statvfs(path, s) card_space(path, s)
#define clock_gettime card_clock
