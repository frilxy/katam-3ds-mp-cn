// The log on the bottom screen, during play. Only what changed is drawn, a few
// rows per refresh, so it costs little even while lines pour in.
#pragma once
#include "../logring.h"

// Where the touch screen parts are.
#define LOG_TOP 28
#define LOG_ROW_H 12
#define LOG_BOTTOM (LOG_TOP + LOG_ROWS * LOG_ROW_H)
enum { LOG_REPORT_X = 2, LOG_LEAVE_X = 126, LOG_LIVE_X = 226, LOG_REPORT_W = 122, LOG_LEAVE_W = 98, LOG_LIVE_W = 92 };

void log_draw_reset(void); // something else was on the screen
// header: at most two lines, or NULL to keep what is there.
void log_draw(const LogScroll *s, const char *header, const char *report); // report: what came of the last one, or NULL
