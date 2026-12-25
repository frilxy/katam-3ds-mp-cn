// The last events, for the log on the bottom screen. Any thread may add one: it
// never waits, and nothing is turned into text until a line is shown.
#pragma once
#include "diag.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOG_LINES 512 // power of two
#define LOG_ROWS 15   // that fit on the screen

typedef enum { LOG_NORMAL, LOG_WARNING, LOG_ERROR } LogLevel;

typedef struct {
    uint32_t number; // counts from 1
    uint32_t ms, frame;
    int32_t a, b;
    const char *text; // a literal
    uint8_t event;    // enum diag_event
} LogLine;

void log_clock(uint32_t ms, uint32_t frame); // once per refresh: what the next lines are stamped with
void log_event(enum diag_event e, int32_t a, int32_t b, const char *text);
uint32_t log_newest(void);                     // number of the newest line, 0 = none
bool log_get(uint32_t number, LogLine *out); // false: overwritten, or just being written
LogLevel log_level(const LogLine *l);
void log_format(const LogLine *l, char *out, size_t size);

// Scrolling. `back` is how many lines the bottom row is behind the newest one.
typedef struct {
    bool live; // follow the newest line
    uint32_t bottom; // line on the bottom row when not live
    float carry;
} LogScroll;

void scroll_reset(LogScroll *s);
void scroll_drag(LogScroll *s, float lines, uint32_t newest); // + = towards older lines
uint32_t scroll_line(const LogScroll *s, int row, uint32_t newest); // row 0 = top; 0 = empty row
