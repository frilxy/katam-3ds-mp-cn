#include "log_draw.h"
#include "video.h"
#include <stdio.h>
#include <string.h>

#define ROWS_PER_REFRESH 3

static uint32_t drawn[LOG_ROWS]; // line number in each row
static bool fresh, live_shown;
static const char *report_shown;

void log_draw_reset(void) { fresh = true; }

static void foot(float x, float w, bool lit, const char *label) {
    box(x, LOG_BOTTOM + 3, w, 28, lit ? C2D_Color32(40, 120, 60, 255) : PANEL);
    text_center(x + w / 2, LOG_BOTTOM + 9, 0.48f, WHITE, label);
}

static bool row(int i, uint32_t number) { // false: nothing to show
    static const u32 colours[] = {[LOG_NORMAL] = 0xFFE8E0E0, [LOG_WARNING] = 0xFF5ADCFF, [LOG_ERROR] = 0xFF505AFF};
    float y = (float)(LOG_TOP + i * LOG_ROW_H);
    LogLine l;
    char s[140];
    box(0, y, 320, LOG_ROW_H, C2D_Color32(10, 10, 20, 255));
    if (!log_get(number, &l)) return false;
    log_format(&l, s, sizeof s);
    text_fit(2, y, 0.38f, colours[log_level(&l)], 316, s);
    return true;
}

void log_draw(const LogScroll *s, const char *header, const char *report) {
    uint32_t newest = log_newest();
    if (fresh) {
        video_bottom(C2D_Color32(10, 10, 20, 255));
        for (int i = 0; i < LOG_ROWS; i++) drawn[i] = 0;
    }
    bool begun = fresh;
    if (header) {
        if (!begun) video_bottom_keep(), begun = true;
        box(0, 0, 320, LOG_TOP - 1, PANEL);
        const char *second = strchr(header, '\n');
        char line[160];
        snprintf(line, sizeof line, "%.*s", second ? (int)(second - header) : 159, header);
        text_fit(3, 1, 0.4f, WHITE, 314, line);
        if (second) text_fit(3, 13, 0.4f, WHITE, 314, second + 1);
    }
    if (fresh || s->live != live_shown || report != report_shown) {
        if (!begun) video_bottom_keep(), begun = true;
        live_shown = s->live, report_shown = report;
        foot(LOG_REPORT_X, LOG_REPORT_W, report != NULL, report ? report : "Report problem");
        foot(LOG_LEAVE_X, LOG_LEAVE_W, false, "Leave game");
        foot(LOG_LIVE_X, LOG_LIVE_W, s->live, s->live ? "live" : "to live");
    }
    int budget = ROWS_PER_REFRESH;
    for (int i = LOG_ROWS - 1; i >= 0 && budget; i--) { // newest first
        uint32_t want = scroll_line(s, i, newest);
        if (want == drawn[i]) continue;
        if (!begun) video_bottom_keep(), begun = true;
        drawn[i] = row(i, want) || newest - want > 8 ? want : 0; // a new line may still be being written
        budget--;
    }
    fresh = false;
}
