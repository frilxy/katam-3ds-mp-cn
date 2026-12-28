// By which rectangle the game creates and removes objects: the original view, or the wide picture.
#pragma once
#include "wide_rect.h"
// In the last two bytes of LevelInfo, which the original does not use. Set when a room is entered.
#define PORT_WIDE(level) (((unsigned char *)(level))[0x666])
// Set as long as a player is in the room, once something there was not created early for want of tasks: see PortHolds.
#define PORT_HELD(level) (((unsigned char *)(level))[0x667])
// Of 128. From here on nothing is created earlier than the original would.
#ifndef PORT_TASK_LIMIT
#define PORT_TASK_LIMIT 96
#endif

struct PortView { int x, y, w, h; };

// The view of a level for a camera position (24.8), with its size.
#define PORT_VIEW(level, fx, fy) ({ \
    struct PortView v_ = { (fx) >> 8, (fy) >> 8, 240, 160 }; \
    if (PORT_WIDE(level)) { \
        PortWideCorner((level)->currentRoom, (level)->roomWidth, (level)->roomHeight, v_.x, v_.y, &v_.x, &v_.y); \
        v_.w = PORT_VIEW_W; \
        v_.h = PORT_VIEW_H; \
    } \
    v_; \
})
// Tiles that the view of a level has more than the original's.
#define PORT_MORE_X(level) (PORT_WIDE(level) ? (PORT_VIEW_W - 240) / 16 : 0)
#define PORT_MORE_Y(level) (PORT_WIDE(level) ? (PORT_VIEW_H - 160) / 16 : 0)
// The middle of the local player's view.
#define PORT_MIDDLE(axis, size) ({ \
    const struct LevelInfo *l_ = &gCurLevelInfo[gLocalPlayerId]; \
    PORT_WIDE(l_) ? (PORT_VIEW(l_, l_->viewportPosition.x, l_->viewportPosition.y).axis + (PORT_VIEW_##size) / 2) << 8 \
        : l_->viewportPosition.axis + (240 * !(#axis[0] - 'x') + 160 * !!(#axis[0] - 'x')) * 128; })
#define PORT_VIEW_w PORT_VIEW_W
#define PORT_VIEW_h PORT_VIEW_H

#define PORT_VIEW_OF(level) ({ const struct LevelInfo *o_ = (level); PORT_VIEW(o_, o_->viewportPosition.x, o_->viewportPosition.y); })
// Its left and upper edge in 24.8, the original's with its fraction.
#define PORT_LEFT(level) (PORT_WIDE(level) ? PORT_VIEW_OF(level).x * 0x100 : (level)->viewportPosition.x)
#define PORT_TOP(level) (PORT_WIDE(level) ? PORT_VIEW_OF(level).y * 0x100 : (level)->viewportPosition.y)

// What uses itself up waits with it until the original would have created it here, near the original view of any player,
// and again after the original would have removed it, unless it has begun or was hit. Kept in bits of the object that the original does not use, so it
// is part of every snapshot. Always 1 by the original's rule.
struct Object;
int PortHere(struct Object *object);
int PortBegin(struct Object *object); // the same at the start of something that then goes on to its end
void PortMark(int player, int all);
int PortWaits(struct Object *object);
struct ObjectBase;
int PortApart(struct ObjectBase *attack, struct ObjectBase *other);
void PortReturn(void);
struct ObjectTemplate;
int PortHolds(int player, const struct ObjectTemplate *what);
void PortLate(int player, int all);
struct ObjectBase;
int PortReach(const struct ObjectBase *attack, const struct ObjectBase *other, int hit);
// What falls down in the goal game is created this many frames earlier than in the original: as long as the slowest and tallest
// one, 64 pixels and 1 pixel a frame, needs from above the wide picture. Some pictures are larger than what can be touched.
#define PORT_FALLS_AHEAD 60
#define PORT_FALLS_MORE 4
void PortFalls(void *object, int frames);
// Where a boss that leaves the view turns: 40 pixels outside, on the right or the left.
#define PORT_SIDE(boss, right, original) ({ \
    const struct LevelInfo *s_ = &gCurLevelInfo[PortLevel((boss)->obj.base.unk56)]; \
    PORT_WIDE(s_) ? (PORT_VIEW_OF(s_).x + (right ? PORT_VIEW_W + 40 : -40)) * 0x100 : (original); })
