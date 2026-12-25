// Addresses inside armsim.
#pragma once
#define SIM_CODE  0x00100000u
#define SIM_LINES 0x02000000u
#define SIM_PAL   0x02008000u
#define SIM_OAM   0x02008400u
#define SIM_VRAM  0x02010000u
#define SIM_FRAME 0x02030000u
#define SIM_WORK  0x02038000u
#define SIM_OUT   0x02040000u
#define SIM_STACK 0x0207F000u
#define SIM_END   0x02080000u
// For the wide renderer: its own memory, the address of the scene in the first word.
#define SIM_WIDE       0x0F000000u
#define SIM_WIDE_FRAME (SIM_WIDE + 0x100u)
#define SIM_WIDE_WORK  (SIM_WIDE + 0x8000u)
#define SIM_WIDE_OUT   (SIM_WIDE + 0x10000u)
