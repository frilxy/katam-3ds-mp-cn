// All that the menu draws, for ranges_seen.c: the test of its pages, and the nametags.
#include "ranges_seen.h"
#define fread ranges_rom
#define ONLY_MENU // the pause screen comes in a game, and then the whole ROM is there
#define main ui_test
#include "ui_test.c"
#undef main
#undef fread

int ranges_menu(int n, char **arg) {
    static uint16_t tex[TAG_TEX_W * TAG_TEX_H];
    static const char *const name[] = {"ABCDEFGHIJKL", "MNOPQRSTUVWX", "YZabcdefghij", "klmnopqrstuv"}, *const more[] = {"wxyz01234567", "89-_. ", "a", "b"};
    int bad = ui_test(n, arg);
    if (!ui_art_ready()) return 2;
    tag_init(tex);
    tag_set(name, NULL), tag_set(more, NULL);
    return bad != 0;
}
