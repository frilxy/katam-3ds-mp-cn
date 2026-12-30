// The fifth row of the Collection Room: our ten paints. Part of port-src/src/collection_room.c (port/patches/paints.patch).
//
// The room has fields 0 to 39, and tables in the ROM for those. Ours are 40 to 49. All that they need is made here from what
// the original has: the cans from its first one, the names from letters of its texts, the row from two of its rows.
//
// The original screen is too low for five rows. While the cursor is on the fifth one, the grid stands one row higher, and
// the first row is not on the screen. The wide picture shows all five: port/ppu/ppu_wide_screens.c.

#define OUR_FIELD NUM_PUBLIC_TREASURES // the first one
#define ROW_HEIGHT 0x15
#define OFF_SCREEN 0x100 // so much lower stands what the original screen has no room for. The wide picture takes it from there

struct PaintRoom {
    struct Unk_081434F8 room; // the original's. Its own functions know no more than this
    struct Sprite can[PAINT_COUNT];
    u32 tiles;                // of the cans: see PaintCans()
    bool8 up;                 // the grid stands higher
    u8 letter[19][10];        // of kLetters: 10 lines, the first column in bit 0
};

// Letters in the English texts: field, column, line on the screen, columns.
static const struct { char letter; u8 field, x, y, w; } kLetters[] = {
    { 'A', 13, 47, 115, 6 }, { 'B', 11, 126, 115, 6 }, { 'C', 11, 105, 115, 6 }, { 'D', 20, 149, 115, 7 },
    { 'E', 13, 150, 115, 6 }, { 'G', 14, 105, 115, 6 }, { 'I', 13, 78, 115, 2 }, { 'L', 2, 119, 115, 6 },
    { 'M', 20, 112, 115, 8 }, { 'N', 13, 81, 115, 8 }, { 'O', 2, 133, 115, 6 }, { 'P', 13, 33, 115, 6 },
    { 'R', 13, 40, 115, 6 }, { 'S', 13, 26, 115, 6 }, { 'T', 13, 90, 115, 6 }, { 'U', 30, 40, 116, 6 },
    { 'V', 31, 26, 116, 7 }, { 'W', 2, 140, 115, 8 }, { 'Y', 13, 54, 115, 6 },
};
static const char kNames[PAINT_COUNT][8] = {
    "COBALT", "MAGENTA", "LAGOON", "OLIVE", "PLUM", "MAUVE", "RAINBOW", "GOLD", "SILVER", "CRYSTAL",
};

static struct Unk_08386A50 Field(u8 i)
{
    if (i >= OUR_FIELD) {
        struct Unk_08386A50 ours = { 0x100 + PAINT_OURS + 1 + i - OUR_FIELD, 0, gUnk_08386A50[24].unk3 }; // text: of the last spray paint

        return ours;
    }
    return gUnk_08386A50[i];
}

static u8 Unlocked(struct Unk_081434F8 *a1, u8 i) { return i >= OUR_FIELD || a1->unk2[i]; }

static u8 Pixel4(const void *chars, u16 cell, int x, int y)
{
    if (cell & 0x400)
        x = 7 - x;
    if (cell & 0x800)
        y = 7 - y;
    return ((const u32 *)chars)[(cell & 0x3FF) * 8 + y] >> x * 4 & 15;
}

// ---- Names -----------------------------------------------------------------------------------

#define TEXT_CHARS 0x6004000
#define TEXT_ROW 13 // of the screen: here its map begins

static const struct TiledBg_082D7850 *Text(u8 field)
{
    return gUnk_082D7850[gUnk_08386664[LANGUAGE_ENGLISH][Field(field).unk3]];
}

// While the background of the texts is still empty.
static void PaintLetters(struct PaintRoom *r)
{
    int at = -1;
    u32 i;
    int x, y;

    for (i = 0; i < ARRAY_COUNT(kLetters); ++i) {
        const struct TiledBg_082D7850 *text = Text(kLetters[i].field);
        const u16 *map = text->tilemap;

        if (at != kLetters[i].field)
            LZ77UnCompVram(text->tileset, (u16 *)TEXT_CHARS);
        at = kLetters[i].field;
        for (y = 0; y < 10; ++y) {
            int line = kLetters[i].y + y - TEXT_ROW * 8;

            for (x = 0; x < kLetters[i].w; ++x) {
                int column = kLetters[i].x + x;

                if (Pixel4((const void *)TEXT_CHARS, map[(line >> 3) * 0x1E + (column >> 3)], column & 7, line & 7))
                    r->letter[i][y] |= 1 << x;
            }
        }
    }
}

// Over the name in the text that has just been loaded.
static void PaintName(struct PaintRoom *r, u8 paint)
{
    enum { X = 13, Y = 14, W = 7, H = 2, TILE = 0x1FF - W * H, FROM = 105, END = 139, TOP = 115, INK = 7 };
    u16 *map = (u16 *)0x600F000;
    u32 tile[W * H][8]; // for the last ones before 0x1FF, which is the empty one of all backgrounds here
    const char *s;
    int x = FROM, i, c, y;

    for (i = 0; i < W * H; ++i) {
        u16 *cell = &map[(Y + i / W) * 0x20 + X + i % W];

        for (y = 0; y < 8; ++y) {
            tile[i][y] = 0;
            for (c = 0; c < 8; ++c) {
                int sx = (X + i % W) * 8 + c, sy = (Y + i / W) * 8 + y;

                if (sx < FROM || sx >= END || sy < TOP || sy >= TOP + 10)
                    tile[i][y] |= Pixel4((const void *)TEXT_CHARS, *cell, c, y) << c * 4;
            }
        }
        *cell = (*cell & 0xF000) | (TILE + i);
    }
    for (s = kNames[paint]; *s; ++s) {
        for (i = 0; kLetters[i].letter != *s; ++i)
            ;
        for (c = 0; c < kLetters[i].w; ++c, ++x)
            for (y = 0; y < 10; ++y)
                if (r->letter[i][y] >> c & 1)
                    tile[((TOP + y) / 8 - Y) * W + x / 8 - X][(TOP + y) & 7] |= INK << (x & 7) * 4;
        ++x;
    }
    CpuCopy32(tile, (void *)(TEXT_CHARS + TILE * 0x20), sizeof(tile));
}

// ---- The grid --------------------------------------------------------------------------------

#define GRID_CHARS 0x6000000
#define GRID_MAP 0x600F800
#define UP_CHARS 0x6008000
#define UP_MAP 0x600E800
#define UP_BGCNT (2 | 2 << 2 | 0x1D << 8) // PPU_ROOM_UP in ppu_wide_screens.c

// The stripes behind everything, in tiles of the room: three colours that move, and turn at every fourth row.
static const u16 kStripes[8][3] = {
    { 0x010, 0x011, 0x012 }, { 0x025, 0x026, 0x024 }, { 0x025, 0x026, 0x024 }, { 0x810, 0x811, 0x812 },
    { 0x411, 0x410, 0x412 }, { 0x026, 0x025, 0x024 }, { 0x026, 0x025, 0x024 }, { 0xC11, 0xC10, 0xC12 },
};

// Line y of the grid with five rows is this line of the original's: a row with the piece that leads to the next one again.
static int GridLine(int y) { return y < 89 ? y : y < 89 + ROW_HEIGHT ? y - 2 * ROW_HEIGHT : y - ROW_HEIGHT; }

// The background with rows two to five. Only the grid moves: not the title, the box, or the stripes.
static void PaintGrid(void)
{
    enum { TOP = 22, BOX = 108 };
    const void *chars = (const void *)GRID_CHARS;
    const u16 *map = (const u16 *)GRID_MAP;
    u16 *up = (u16 *)UP_MAP;
    int i, c, y;

    for (i = 0; i < 30 * 20; ++i) {
        int cx = i % 30, cy = i / 30;
        u32 *tile = (u32 *)(UP_CHARS + i * 0x20);

        up[cy * 0x20 + cx] = i;
        for (y = 0; y < 8; ++y) {
            int line = cy * 8 + y, from = line >= TOP && line < BOX ? GridLine(line + ROW_HEIGHT) : line;
            u32 row = 0;

            for (c = 0; c < 8; ++c) {
                u32 v = Pixel4(chars, map[(from >> 3) * 0x20 + cx], c, from & 7);

                if (line == TOP || (from != line && v >= 4 && v <= 6))
                    v = Pixel4(chars, kStripes[cy % 8][cx % 3], c, y);
                row |= v << c * 4;
            }
            tile[y] = row;
        }
    }
}

// Where the sprites of the grid are now.
static void PaintPlaces(struct PaintRoom *r)
{
    int up = r->up ? ROW_HEIGHT : 0;
    u8 i;

    for (i = 0; i < NUM_PUBLIC_TREASURES; ++i)
        if (r->room.unk2[i])
            r->room.unk40[i].y = ROW_HEIGHT * (i / 10) + 0x23 - up + (r->up && i < 10 ? OFF_SCREEN : 0);
    for (i = 0; i < PAINT_COUNT; ++i)
        r->can[i].y = ROW_HEIGHT * 4 + 0x23 - up + (r->up ? 0 : OFF_SCREEN);
    gBgCntRegs[0] = r->up ? UP_BGCNT : gUnk_0838665C[0] | 0x1F << 8;
}

// After the cursor has moved.
static void PaintCursor(struct Unk_081434F8 *a1)
{
    struct PaintRoom *r = (void *)a1;

    if (r->up != (a1->unk2A >= OUR_FIELD)) {
        r->up = !r->up;
        PaintPlaces(r);
    }
    if (r->up)
        a1->unk40[NUM_PUBLIC_TREASURES].y -= ROW_HEIGHT;
}

// ---- The cans --------------------------------------------------------------------------------

// Four times four tiles: for the first paint of a palette, for the second one, for RAINBOW and for CRYSTAL. The last two look
// like the first; the drawing knows them by their tiles and gives them their sheen.
static void PaintCans(struct PaintRoom *r)
{
    const u32 *from = (const u32 *)0x087E6E2C; // animation 0x388, variant 1
    int kind, i, c;

    r->tiles = VramMalloc(0x10);
    for (kind = 0; kind < 4; ++kind) {
        for (i = 0; i < 4 * 8; ++i) {
            u32 row = 0;

            for (c = 0; c < 8; ++c) {
                u32 v = from[i] >> c * 4 & 15, ours = kPaintCanEntry[kind == 1][v];

                row |= (ours ? ours : v) << c * 4;
            }
            ((u32 *)r->tiles)[kind * 4 * 8 + i] = row;
        }
    }
    CpuCopy16(kPaintCans, &gObjPalette[0xC0], sizeof(kPaintCans));
    gMainFlags |= MAIN_FLAG_OBJ_PALETTE_SYNC_ENABLE;
    for (i = 0; i < PAINT_COUNT; ++i) {
        int colour = PAINT_OURS + i;
        struct Sprite *sprite = &r->can[i];

        kind = colour == PAINT_RAINBOW ? 2 : colour == PAINT_CRYSTAL ? 3 : colour < PAINT_RAINBOW ? i & 1 : colour == PAINT_SILVER;
        SpriteInitNoPointer2(sprite, r->tiles + kind * 4 * 0x20, 0x3C0, 0x388, 1, 0, 0xFF, 0x10,
            0xC + (colour < PAINT_RAINBOW ? i >> 1 : 3), 0x16 * i + 0x15, 0, 0xC0000); // its tiles and palette are there
    }
    PaintPlaces(r);
}

static void PaintDisplay(struct Unk_081434F8 *a1)
{
    struct PaintRoom *r = (void *)a1;
    u8 i;

    for (i = 0; i < PAINT_COUNT; ++i)
        DisplaySprite(&r->can[i]);
}

static struct PaintRoom *ActivePaintRoom(void)
{
    const struct Task *t;

    for (t = gTaskPtrs[0]; t && (uintptr_t)t != IWRAM_START; t = (const void *)(uintptr_t)(IWRAM_START + t->next))
        if (t->main == sub_08145620)
            return (struct PaintRoom *)TaskGetStructPtr((struct Task *)t);
    return 0;
}

u32 PortPaintRoomTiles(void)
{
    struct PaintRoom *r = ActivePaintRoom();
    return r ? r->tiles : 0;
}

// The UI must not disclose the contents of a locked field.
int PortCollectionField(void)
{
    struct PaintRoom *r = ActivePaintRoom();
    if (!r) return -1;
    u8 i = r->room.unk2A;
    return i < OUR_FIELD + PAINT_COUNT && Unlocked(&r->room, i) ? (int)i : -2;
}
