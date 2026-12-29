// Nametags over the Kirbys: letters in the player's colour with a dark edge, and a small pointer.
// They only read positions. A tag is drawn into its texture when it changes, never in a game frame
// that does not change one; a frame costs two quads per Kirby.
#pragma once
#include "../nametag.h"
#include "ui.h"

#define TAG_TEX_W 256
#define TAG_TEX_H 128 // RGBA5551, laid out like the map's textures

void tag_init(uint16_t *texels);
// Draws what has changed. tag NULL or "" = none; colour as for name_colour(), NULL: that of the slots. True: the texture
// must be flushed.
bool tag_set(const char *const tag[4], const uint8_t colour[4]);

typedef struct {
    int x, y; // of the head, in GBA pixels, see AppPlayerPos
    bool visible;
} TagHead;

// Once per picture. enlarged: the picture is shown 1.5 times as large, so the tags use the larger
// letters; their pixels are never scaled. Tags that would lie over each other are stacked.
// Returns the number of quads, to be drawn in this order.
#define TAG_QUADS 8
int tag_layout(const TagHead head[4], bool enlarged, Rect view, Rect seen, MapQuad out[TAG_QUADS]);

// While the game stands still, at the top of the picture: "Waiting for NAME...", or "Reconnecting..." with who = -1. The name
// is the one of the last tag_set(). Returns the number of quads.
#define TAG_WAITING_QUADS 3
int tag_waiting(int who, Rect seen, MapQuad out[TAG_WAITING_QUADS]);
