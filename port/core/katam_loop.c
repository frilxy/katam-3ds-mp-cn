// The game's main loop, stopping after every turn. Its only wait is VBlankIntrWait(), which
// returns at once here (katam_frame.c), so a frame is a plain function call.
static int KatamLoopAgain(void);
#undef PORT_LOOP_AGAIN
#define PORT_LOOP_AGAIN KatamLoopAgain()
#include "src/main.c"
#include "katam_int.h"

static bool8 sTurnTaken; // FALSE between frames

static int KatamLoopAgain(void)
{
    return sTurnTaken = !sTurnTaken;
}

void KatamGameBoot(void)
{
    GameInit();
    sub_080001CC();
}

void KatamGameLoopOnce(void)
{
    gMainFlags &= ~0x40000; // sleep mode would wait for buttons inside the frame
    GameLoop();
}
