// The name on the pause screens, for pause_test.js: port/ctr/pause.c and ui_pause.c in the node build of the game.
#include "../source/ui/ui_int.h"
#include "../source/ui/ui_pause.h"

static AppPause at;
bool CtrPause(AppPause *out);

void PauseTestInit(uint32_t rom_size) {
    const MapMemory mem = {.rom = (const uint8_t *)0x08000000, .rom_size = rom_size, .ewram = (const uint8_t *)0x02000000, .iwram = (const uint8_t *)0x03000000};
    art_from_rom(&mem);
    pause_init();
}

const AppPause *PauseTestAsk(void) { return CtrPause(&at) ? &at : 0; }

void PauseTestDraw(const int32_t *p, const char *tag) {
    AppPicture pic = {.pixels = (const uint16_t *)p[0], .width = p[1], .height = p[2], .stride = p[3], .left = p[4], .top = p[5], .colours = APP_BGR555};
    if (CtrPause(&at)) pause_draw(&pic, &at, tag);
}
