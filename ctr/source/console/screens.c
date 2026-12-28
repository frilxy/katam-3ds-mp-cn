#include "screens.h"
#include "video.h"

void draw_shade(float width, float black) {
    if (black > 0) box(0, 0, width, 240, C2D_Color32f(0, 0, 0, black));
}
