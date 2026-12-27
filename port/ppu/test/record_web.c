// Node build only. Holds both renderers, so that the same program can run the game with either:
// the game keeps function pointers in its memory, which differ between two programs.
// Also shows every captured frame to test/play.js before it is drawn.
#include <emscripten.h>
#include <string.h>

#include "ppu_port.h"

extern uint32_t gPortFramebuffer[240 * 160], RefFramebuffer[240 * 160];
void FastRenderFrame(void);
void RefRenderFrame(void);
static int reference;

void EMSCRIPTEN_KEEPALIVE UseReference(void) { reference = 1; }

void PortRenderFrame(void) {
    if (!reference) {
        FastRenderFrame();
        return;
    }
    RefRenderFrame();
    memcpy(gPortFramebuffer, RefFramebuffer, sizeof gPortFramebuffer);
}

EM_JS(void, js_capture, (const PpuCapture *c, const uint8_t *vram), {
    if (Module['onCapture']) Module['onCapture'](c, vram);
});

static int show(PpuCapture *c, void *user) {
    (void)user;
    ppu_capture_fill(c);
    js_capture(c, c->vram);
    return 0;
}

__attribute__((constructor)) static void install(void) { PpuPortSetDraw(show, 0); }
