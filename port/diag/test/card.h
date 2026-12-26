/* Included before every source of test_card: writes go through a card that can be full (test_card.c). */
#include <stdio.h>
#include <sys/statvfs.h>
#include <unistd.h>
ssize_t card_write(int fd, const void *p, size_t n);
int card_space(const char *path, struct statvfs *s);
#define write card_write
#define statvfs(path, s) card_space(path, s)
