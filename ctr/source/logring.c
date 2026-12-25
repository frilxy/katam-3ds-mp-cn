#include "logring.h"
#include <stdio.h>
#include <string.h>

static LogLine ring[LOG_LINES];
static uint32_t count, now_ms, now_frame; // atomic

static uint32_t load(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }

void log_clock(uint32_t ms, uint32_t frame) {
    __atomic_store_n(&now_ms, ms, __ATOMIC_RELAXED);
    __atomic_store_n(&now_frame, frame, __ATOMIC_RELAXED);
}

void log_event(enum diag_event e, int32_t a, int32_t b, const char *text) {
    uint32_t number = __atomic_add_fetch(&count, 1, __ATOMIC_ACQ_REL);
    LogLine *l = &ring[number % LOG_LINES];
    __atomic_store_n(&l->number, 0, __ATOMIC_RELEASE); // not to be read until it is whole
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&l->ms, load(&now_ms), __ATOMIC_RELAXED);
    __atomic_store_n(&l->frame, load(&now_frame), __ATOMIC_RELAXED);
    __atomic_store_n(&l->a, a, __ATOMIC_RELAXED);
    __atomic_store_n(&l->b, b, __ATOMIC_RELAXED);
    __atomic_store_n(&l->text, text, __ATOMIC_RELAXED);
    __atomic_store_n(&l->event, (uint8_t)e, __ATOMIC_RELAXED);
    __atomic_store_n(&l->number, number, __ATOMIC_RELEASE);
}

uint32_t log_newest(void) { return load(&count); }

bool log_get(uint32_t number, LogLine *out) {
    const LogLine *l = &ring[number % LOG_LINES];
    if (!number || load(&l->number) != number) return false;
    out->number = number;
    out->ms = __atomic_load_n(&l->ms, __ATOMIC_RELAXED);
    out->frame = __atomic_load_n(&l->frame, __ATOMIC_RELAXED);
    out->a = __atomic_load_n(&l->a, __ATOMIC_RELAXED);
    out->b = __atomic_load_n(&l->b, __ATOMIC_RELAXED);
    out->text = __atomic_load_n(&l->text, __ATOMIC_RELAXED);
    out->event = __atomic_load_n(&l->event, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return load(&l->number) == number; // else it was replaced while being copied
}

LogLevel log_level(const LogLine *l) {
    switch (l->event) {
    case DIAG_E_ASSERT:
    case DIAG_E_DESYNC:
    case DIAG_E_BAD_DMA: return LOG_ERROR;
    case DIAG_E_STUB:
    case DIAG_E_CPU_SWITCH:
    case DIAG_E_SLEEP:
    case DIAG_E_HOME: return LOG_WARNING;
    case DIAG_E_SAVE: return l->a < 0 ? LOG_ERROR : LOG_NORMAL;
    case DIAG_E_WIFI: return l->b == 0 ? LOG_WARNING : LOG_NORMAL;
    default: return LOG_NORMAL;
    }
}

void log_format(const LogLine *l, char *out, size_t size) {
    static const char *const names[DIAG_E_COUNT] = {
        [DIAG_E_APP_STATE] = "app",   [DIAG_E_LOBBY] = "session",   [DIAG_E_ROOM] = "room", [DIAG_E_DEATH] = "death",
        [DIAG_E_BOSS] = "boss",       [DIAG_E_SAVE] = "save",       [DIAG_E_STUB] = "stub", [DIAG_E_BAD_DMA] = "bad DMA",
        [DIAG_E_ASSERT] = "ASSERT",   [DIAG_E_HOME] = "HOME",       [DIAG_E_SLEEP] = "sleep", [DIAG_E_WIFI] = "wifi",
        [DIAG_E_DESYNC] = "DESYNC",   [DIAG_E_CPU_SWITCH] = "cpu",  [DIAG_E_REPORT] = "report", [DIAG_E_NOTE] = "note"};
    const char *name = l->event < DIAG_E_COUNT ? names[l->event] : "?";
    uint32_t s = l->ms / 1000;
    snprintf(out, size, "%u:%02u.%u #%u %s %d %d%s%s", (unsigned)(s / 60), (unsigned)(s % 60), (unsigned)(l->ms / 100 % 10),
             (unsigned)l->frame, name, (int)l->a, (int)l->b, l->text ? "  " : "", l->text ? l->text : "");
}

void scroll_reset(LogScroll *s) { *s = (LogScroll){.live = true}; }

void scroll_drag(LogScroll *s, float lines, uint32_t newest) {
    s->carry += lines;
    int whole = (int)s->carry; // towards zero
    s->carry -= (float)whole;
    if (!whole) return;
    int64_t bottom = (int64_t)(s->live ? newest : s->bottom) - whole;
    int64_t oldest = newest > LOG_LINES - 16 ? (int64_t)newest - (LOG_LINES - 16) : 1; // the rest may vanish any moment
    int64_t lowest = oldest + LOG_ROWS - 1;
    if (bottom < lowest) bottom = lowest;
    s->live = bottom >= (int64_t)newest;
    if (!s->live) s->bottom = (uint32_t)bottom;
}

uint32_t scroll_line(const LogScroll *s, int row, uint32_t newest) {
    uint32_t bottom = s->live ? newest : s->bottom, up = (uint32_t)(LOG_ROWS - 1 - row);
    return bottom > up ? bottom - up : 0;
}
