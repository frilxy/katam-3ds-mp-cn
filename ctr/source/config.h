#pragma once
#include "nametag.h"
#include "netaddr.h"

#define CONFIG_TEXT_MAX 512

typedef struct {
    char tag[NAMETAG_MAX + 1];     // "" = not set yet
    char server[NETADDR_TEXT_MAX]; // "" = none yet
    bool big_picture;              // 1.5x instead of 1x
    bool late_input;               // see pacing.h; off only to compare latency
    bool mac_link;                 // wireless diagnostics link; off by default
    bool log_view;                 // bottom screen in play: the log instead of the map
} Config;

void config_defaults(Config *c);
// Lines of key=value. Unknown keys and bad values are ignored, so a damaged
// file costs settings, never a start. text need not be terminated.
void config_parse(Config *c, const char *text, size_t len);
size_t config_format(const Config *c, char out[CONFIG_TEXT_MAX]);
