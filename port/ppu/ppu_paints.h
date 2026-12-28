// The moving spray paints of port/core/paints.h, as the picture shows them. The game itself keeps their first colours: nothing
// here is written to it, nor part of a snapshot or a checksum. A paint is known by its colours in the sprite palettes.
#pragma once
#include <stdbool.h>
#include "ppu_capture.h"

#ifdef __cplusplus
extern "C" {
#endif

// For each drawn frame, before anything else is done with it. Puts the present colours into the capture's palettes, and
// fills in c->sheens. in_play: sprite palettes 0 to 3 are those of the four Kirbys. wide: the sprites of the scene have a middle.
void PpuPaints(PpuCapture *c, bool in_play, bool wide);
// Where the Kirby in this slot is in the picture, if that is not where the original shows him.
void PpuPaintsPlace(int slot, int x, int y);

#ifdef __cplusplus
}
#endif
