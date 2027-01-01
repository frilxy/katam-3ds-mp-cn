// The rectangle of the wide picture. Picture and game both go by it.
#pragma once
#define PORT_VIEW_W 400
#define PORT_VIEW_H 240

// The left upper corner of the wide picture for a camera, all in room pixels. Picture and game both go by it.
static inline void PortWideCorner(int room, int width, int height, int cam_x, int cam_y, int *x, int *y)
{
    int least_x = 8, most_x = width - 8 - PORT_VIEW_W, least_y = 8, most_y = height - 40 - PORT_VIEW_H;

    *x = cam_x - (PORT_VIEW_W - 240) / 2;
    *y = cam_y - (PORT_VIEW_H - 160) / 2;
    if (most_x < least_x)
        least_x = most_x = (width - PORT_VIEW_W) / 2;
    if (most_y < least_y)
        least_y = most_y = height - 40 - PORT_VIEW_H; // no lower than the original: what falls down a pit lies right below
    if (room == 919) // the flight to Dark Mind's last form: it has no upper or lower end. SKY_ROOM in ppu_wide_game.c
        least_y = most_y = *y;
    *x = *x < least_x ? least_x : *x > most_x ? most_x : *x;
    *y = *y < least_y ? least_y : *y > most_y ? most_y : *y;
    *x = *x > cam_x ? cam_x : *x < cam_x + 240 - PORT_VIEW_W ? cam_x + 240 - PORT_VIEW_W : *x;
    *y = *y > cam_y ? cam_y : *y < cam_y + 160 - PORT_VIEW_H ? cam_y + 160 - PORT_VIEW_H : *y;
}
