#include "update.h"
#include <stdio.h>
#include <string.h>

bool update_version(const char *text, int out[3]) {
    int n = 0;
    if (*text == 'v') text++;
    for (int i = 0; i < 3; i++) {
        int digits = 0, v = 0;
        for (; *text >= '0' && *text <= '9' && digits < 4; text++, digits++) v = v * 10 + *text - '0';
        if (!digits || digits > 3) return false;
        out[i] = v, n++;
        if (i < 2 && *text++ != '.') return false;
    }
    return n == 3 && !*text;
}

bool update_latest(const char *answer, int out[3]) {
    static const char key[] = "\"tag_name\"";
    char tag[16];
    const char *p = strstr(answer, key);
    if (!p) return false;
    p += sizeof key - 1;
    while (*p == ' ' || *p == ':') p++;
    if (*p++ != '"') return false;
    const size_t n = strcspn(p, "\"");
    if (p[n] != '"' || n >= sizeof tag) return false;
    memcpy(tag, p, n), tag[n] = 0;
    return update_version(tag, out);
}

bool update_newer(const int own[3], const int latest[3]) {
    for (int i = 0; i < 3; i++)
        if (latest[i] != own[i]) return latest[i] > own[i];
    return false;
}

void update_text(const char *own, const char *answer, char *out, size_t size) {
    int mine[3], theirs[3];
    out[0] = 0;
    if (update_version(own, mine) && update_latest(answer, theirs) && update_newer(mine, theirs))
        snprintf(out, size, "Update available: %d.%d.%d", theirs[0], theirs[1], theirs[2]);
}
