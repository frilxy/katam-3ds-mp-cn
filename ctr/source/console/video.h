// Screens. How a frame reaches the display, and where its delay comes from:
//
//   refresh N       main.c wakes up. The previous picture starts to scan out.
//   + late start    sleep until just enough time is left (pacing.h)
//   + read buttons  the system samples them about every 4 ms, so they are
//                   0-4 ms old at this point
//   + simulate, tile the picture, queue the GPU work
//   + GPU draws, then copies to the back framebuffer, then swaps. citro3d swaps
//     from the "queue finished" callback, not at some later frame
//   refresh N+1     the new picture starts to scan out
//
// So buttons-to-scan-out is one refresh (16.7 ms) at most, minus the late start.
// Nothing here queues a second frame: the display is double buffered and the GPU
// has always finished frame N before frame N+1 is built.
#pragma once
#include "../nametag.h"
#include "../picture.h"
#include <3ds.h>
#include <citro2d.h>

#define WHITE C2D_Color32(255, 255, 255, 255)
#define GREY C2D_Color32(170, 175, 195, 255)
#define NAVY C2D_Color32(24, 20, 52, 255)
#define PANEL C2D_Color32(60, 52, 110, 255)
#define SHADE C2D_Color32(0, 0, 0, 170)

bool video_init(void);
void video_chip_picture(bool on); // lets the graphics chip make the texture, if the game library can draw for that. Before the first frame
void video_exit(void);
#ifdef AUTOTEST
void video_chip_deaf(void); // as if the graphics chip did not answer any more
#endif

u32 video_wait_refresh(void); // sleeps to the next top-screen refresh; returns how many passed since last time
u64 video_refreshed_at(void); // when the refresh began that the last video_wait_refresh() returned for, system ticks
void video_forget_refreshes(void); // after a pause: do not count what went by

bool video_begin(void); // false: the GPU had not finished the previous frame in time
void video_top(u32 clear);
void video_bottom(u32 clear); // only when it needs redrawing; otherwise the old picture stays
void video_bottom_keep(void); // to draw over parts of the old picture
void video_end(void);
float video_gpu_ms(void); // last finished frame

// The game picture. A frame keeps its own size and place, so a change of size
// arrives on the screen together with the first picture that has it.
void video_forget_picture(void);         // a new game: nothing to draw until the first frame
void video_upload_picture(const AppPicture *p); // between video_begin() and video_end()
void video_keep_caches(bool on); // for the speed test: outside of a frame only the picture is written back
void video_wait_chip(void); // until the last upload is a texture. Only needed for uploads outside of a frame, to time what follows
void video_upload_ticks(uint32_t *convert, uint32_t *flush); // how long the last upload took: conversion, cache flush
PicturePlace video_show_picture(PictureSize want); // draws the last upload on the top screen; w = 0: there is none

// Text in the console's own font. Line height is 30 * scale.
void text(float x, float y, float scale, u32 colour, const char *s);
void text_center(float x, float y, float scale, u32 colour, const char *s);
void text_wrap(float x, float y, float scale, u32 colour, float width, const char *s);
void text_fit(float x, float y, float scale, u32 colour, float width, const char *s); // one line: narrower, then cut
float text_width(float scale, const char *s);
void box(float x, float y, float w, float h, u32 colour);
u32 player_rgba(int slot);
