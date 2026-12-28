// The graphics chip turns a picture into a texture. The picture has the texture's colours already (RGBA5551; the
// alpha bit may be 0), lies in linear memory and has lines as long as the texture's: 512 pixels wide, 256 classic.
#pragma once
#include "../app.h"
#include "../app_wide.h"
#include "../video_conv.h"
#include <3ds.h>
#include <citro3d.h>

#define GX_WIDE_H APP_WIDE_H
#define GX_CLASSIC_H 176 // the picture and its repeated row, up to a multiple of 16
#define GX_WIDE_BYTES (VTEX_WIDE_W * GX_WIDE_H * 2u)
#define GX_CLASSIC_BYTES (VTEX_SIZE * GX_CLASSIC_H * 2u)

// Between C3D_FrameBegin() and C3D_FrameEnd() it is only put into the queue, before what is drawn later; the end
// also writes back the cache. Elsewhere the cache is up to the caller, and the chip may still be at work when this
// returns: citro3d waits for the event of a finished transfer, which the transfer before this one has left behind.
static inline void picture_gx_start(const u16 *from, C3D_Tex *to, bool wide) {
    const u32 size = wide ? GX_BUFFER_DIM(VTEX_WIDE_W, GX_WIDE_H) : GX_BUFFER_DIM(VTEX_SIZE, GX_CLASSIC_H);
    C3D_SyncDisplayTransfer((u32 *)from, size, (u32 *)to->data, size,
                            GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) |
                                GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB5A1) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1) |
                                GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
}

// Until the chip has done all it was given. Not between C3D_FrameBegin() and C3D_FrameEnd(): there nothing runs yet,
// and this returns at once. libctru has one queue at a time and does not look at the first argument.
static inline void picture_gx_wait(void) { gxCmdQueueWait(NULL, -1); }

static inline void picture_gx(const u16 *from, C3D_Tex *to, bool wide) {
    picture_gx_start(from, to, wide);
    picture_gx_wait();
}

// The last column and row once more, as video_tile() does it, so that smoothing does not mix in black.
static inline void picture_gx_edges(u16 *p) {
    for (int y = 0; y < APP_FB_H; y++) p[y * VTEX_SIZE + APP_FB_W] = p[y * VTEX_SIZE + APP_FB_W - 1];
    for (int x = 0; x <= APP_FB_W; x++) p[APP_FB_H * VTEX_SIZE + x] = p[(APP_FB_H - 1) * VTEX_SIZE + x];
}
