// The last few seconds of one number, for the debug overlay.
#pragma once
#include <stdint.h>

#define GRAPH_LEN 128

typedef struct {
    float v[GRAPH_LEN];
    uint32_t count;
} Graph;

static inline void graph_add(Graph *g, float v) { g->v[g->count++ % GRAPH_LEN] = v; }

// Height of bar i (0 = oldest, GRAPH_LEN - 1 = newest) when `full` fills h pixels.
static inline float graph_bar(const Graph *g, int i, float full, float h) {
    float b = g->v[(g->count + (uint32_t)i) % GRAPH_LEN] * h / full;
    return b > h ? h : b > 0 ? b : 0;
}
