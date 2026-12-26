#include "screens.h"
#include "video.h"

void draw_shade(float width, float black) {
    if (black > 0) box(0, 0, width, 240, C2D_Color32f(0, 0, 0, black));
}

void draw_notice(float y, const char *notice) {
    if (!notice || !*notice) return;
    box(0, y, 320, 48, C2D_Color32(110, 50, 40, 255));
    text_wrap(8, y + 3, 0.42f, WHITE, 304, notice);
}
