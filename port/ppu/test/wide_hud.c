// hud.c with three of its static functions made visible, as the console build does with objcopy.
#define UpdateGameplayHud HudUpdateGameplayHud
#define UpdateBorrowLifeHud HudUpdateBorrowLifeHud
#define UpdateGameOverHudIndicators HudUpdateGameOverHudIndicators
#include "src/hud.c"
#undef UpdateGameplayHud
#undef UpdateBorrowLifeHud
#undef UpdateGameOverHudIndicators
void UpdateGameplayHud(void) __attribute__((alias("HudUpdateGameplayHud")));
void UpdateBorrowLifeHud(void) __attribute__((alias("HudUpdateBorrowLifeHud")));
void UpdateGameOverHudIndicators(void) __attribute__((alias("HudUpdateGameOverHudIndicators")));
