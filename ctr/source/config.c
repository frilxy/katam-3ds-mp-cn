#include "config.h"
#include <stdio.h>
#include <string.h>

void config_defaults(Config *c) {
    memset(c, 0, sizeof *c);
    c->picture = CONFIG_PICTURE;
    c->late_input = true;
    buttons_defaults(c->button);
}

static void flag(bool *out, const char *v) {
    if (strcmp(v, "0") == 0) *out = false;
    if (strcmp(v, "1") == 0) *out = true;
}

void config_parse(Config *c, const char *text, size_t len) {
    const char *end = text + len, *why;
    config_defaults(c);
    while (text < end) {
        const char *nl = memchr(text, '\n', (size_t)(end - text));
        size_t n = (size_t)((nl ? nl : end) - text);
        char line[8 + BUTTONS_TEXT_MAX];
        if (n && text[n - 1] == '\r') n--; // edited on a PC
        if (n < sizeof line && !memchr(text, 0, n)) {
            memcpy(line, text, n);
            line[n] = 0;
            char *v = strchr(line, '=');
            if (v) {
                *v++ = 0;
                NetAddr a;
                if (!strcmp(line, "nametag") && nametag_valid(v, &why)) strcpy(c->tag, v);
                if (!strcmp(line, "server") && netaddr_parse(v, &a, &why)) netaddr_format(&a, c->server);
                if (!strcmp(line, "picture")) picture_parse(&c->picture, v);
                if (!strcmp(line, "late_input")) flag(&c->late_input, v);
                if (!strcmp(line, "mac_link")) flag(&c->mac_link, v);
                if (!strcmp(line, "buttons")) buttons_parse(c->button, v);
            }
        }
        text = nl ? nl + 1 : end;
    }
}

size_t config_format(const Config *c, char out[CONFIG_TEXT_MAX]) {
    char buttons[BUTTONS_TEXT_MAX];
    buttons_format(c->button, buttons);
    return (size_t)snprintf(out, CONFIG_TEXT_MAX, "nametag=%s\nserver=%s\npicture=%s\nlate_input=%d\nmac_link=%d\nbuttons=%s\n", c->tag,
                            c->server, picture_key[c->picture], c->late_input, c->mac_link, buttons);
}
