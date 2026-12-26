// Between ranges_ui.c and ranges_seen.c.
#pragma once
#include <stdint.h>
#include <stdio.h>
size_t ranges_rom(void *to, size_t size, size_t n, FILE *f); // instead of fread(); after it reads are watched
int ranges_menu(int n, char **arg);                          // all of ui_test.c
