#include "katam_int.h"
#include "main.h"
#include "save.h"
#include "functions.h"
#include "kirby.h"
#include "task.h"
#include "malloc_vram.h"
#include "malloc_ewram.h"
#include "code_0800ECAC.h"
#include "code_080332BC.h"
#include "palette.h"
#include "treasures.h"
#include "collection_room.h"
#include "port/dma.h"
#include "port/backend.h"
#include "port/port.h"

void sub_08031C70(u8);
void sub_08031CD4(void);
void sub_08138F68(void);

#ifdef __3DS__
// Dividing by zero gives 0 on the cartridge. The compiler's library would give the largest number.
int __aeabi_idiv0(int unused) { return 0; }
#endif

struct KatamSession gKatam;
bool8 gKatamOriginalSearch; // tests only
static struct Task *sRoom; // these two are set by KatamStartRoom(), which no snapshot is taken of
static u8 sRoomColour;
_Static_assert(sizeof(struct Treasures) == KATAM_TREASURES, "what the consoles tell each other");

void KatamBoot(const uint8_t *sram, uint32_t len)
{
    memset(&gKatam, 0, sizeof gKatam);
    memset((void *)GBA_SRAM_BASE, 0xFF, GBA_SRAM_SIZE);
    if (sram)
        memcpy((void *)GBA_SRAM_BASE, sram, len < GBA_SRAM_SIZE ? len : GBA_SRAM_SIZE);
    KatamLatchKeys(0);
    KatamGameBoot();
}

static void AwayWithEverything(void) // the start-up screen, mostly
{
    gPortSession = FALSE;
    gPortCpuSlots = 0;
    TasksDestroyInPriorityRange(0, 0xFFFF);
    gUnk_03003A04 = gUnk_03003790; // and with the copies it asked for, as in sub_08020298
    gUnk_030068B0 = 0;
    gUnk_03006078 = gUnk_030039A4;
    while (PortSweep(1)) // what an earlier session kept
        ;
    VramResetHeapState();
    EwramInitHeap();
}

void KatamStartMenu(void)
{
    memset(&gKatam, 0, sizeof gKatam);
    AwayWithEverything();
    sub_08138B44(); // the page with the files: it reads all three and works out the percentages
    AwayWithEverything();
    // What choosing the first one does, sub_0813CA24
    if (gUnk_0203ACB0[0] < 0)
        gUnk_0203ACB0[0] = 0;
    if (WriteSaveSectionByID(SAVE_BUFFER_TYPE_WORLD_PROPS, 0)) { // despite the name: load
        ClearSaveBuffer(SAVE_BUFFER_TYPE_WORLD_PROPS);
        UpdateSaveBufferByOffset(SAVE_BUFFER_TYPE_WORLD_PROPS, 0);
    }
    gSaveID = 0;
    gUnk_0203ADE0 = -1; // no spray paint chosen, as in sub_08142018
    gKatam.menu = TRUE;
    sub_08138F68();
    gKatam.menu_begun = TRUE;
    gBldRegs.bldCnt = BLDCNT_TGT1_ALL | BLDCNT_EFFECT_DARKEN; // out of the black, not out of the white
}

void KatamStartRoom(const uint8_t treasures[KATAM_TREASURES], uint8_t slot, uint8_t colour)
{
    memset(&gKatam, 0, sizeof gKatam);
    AwayWithEverything();
    memcpy(&gTreasures, treasures, sizeof gTreasures);
    gUnk_0203ADE0 = colour == KATAM_OWN_COLOUR ? -1 : colour;
    gKatam.room = TRUE;
    gKatam.local_slot = slot;
    sRoomColour = colour;
    sub_081434F8();
    for (sRoom = gTasks; sRoom->priority != 0x1000 || !sRoom->main; sRoom++)
        ;
    gBldRegs.bldCnt = BLDCNT_TGT1_ALL | BLDCNT_EFFECT_DARKEN; // out of the black, not out of the white
    gBldRegs.bldY = 0x10;
}

uint8_t KatamRoomColour(void) { return sRoomColour; }

static void RoomFrame(void) // after each frame of it
{
    if (gBldRegs.bldCnt == (BLDCNT_TGT1_ALL | BLDCNT_EFFECT_LIGHTEN)) // B: it would now fade to white and go to the menu
        gKatam.over = TRUE;
    if (gKatam.over)
        return;
    // The game puts it into gUnk_0203ADE0 only when the spray is over, half a second after the Kirby shows it.
    sRoomColour = ((struct Unk_081434F8 *)TaskGetStructPtr(sRoom))->unk1;
    // The Kirby with the present colour is pink there if none was chosen. In this slot it is yellow, red or green then.
    // This is how the room itself colours it, and in time for the picture of this frame.
    if (gKatam.local_slot && sRoomColour == KATAM_OWN_COLOUR) {
        struct Sprite sprite = { 0 };

        SpriteInitNoPointer2(&sprite, 0, 0x7C0, 0x15, gKatam.local_slot, 0, 0xFF, 0x10, 0xA, -0x40, -0x40, 0);
        memcpy((void *)(GBA_PLTT_BASE + 0x200 + 0xA * 0x20), &gObjPalette[0xA * 0x10], 0x20);
    }
}

// What the lobby does once everybody is ready, minus the cable.
void KatamStartSession(uint8_t player_mask, uint8_t local_slot, uint32_t seed, const uint8_t colour[KATAM_PLAYERS])
{
    u16 room[4], i;
    bool32 b[4];
    s32 pos[4][2];
    u8 people = 0, host = 0xFF;

    memset(&gKatam, 0, sizeof gKatam);
    gKatam.online = TRUE;
    gKatam.player_mask = player_mask;
    gKatam.local_slot = local_slot;

    AwayWithEverything();
    EwramMalloc(0x1000); // stays: FindHolders in the port's tools/portify.py needs addresses above this
    memset(gBgPalette, 0, sizeof(gBgPalette));
    memset(gObjPalette, 0, sizeof(gObjPalette));
    gMainFlags |= MAIN_FLAG_BG_PALETTE_SYNC_ENABLE | MAIN_FLAG_OBJ_PALETTE_SYNC_ENABLE;
    gBldRegs.bldCnt = gBldRegs.bldAlpha = gBldRegs.bldY = 0;

    if (gSaveID > 2)
        gSaveID = 0;
    if (WriteSaveSectionByID(SAVE_BUFFER_TYPE_WORLD_PROPS, gSaveID)) // despite the name: load
        ClearSaveBuffer(SAVE_BUFFER_TYPE_WORLD_PROPS);
    // The opening tutorial is written for one person. The four-player demos skip it too.
    if (gAIKirbyState < AI_KIRBY_STATE_NORMAL)
        gAIKirbyState = AI_KIRBY_STATE_NORMAL;

    for (i = 0; i < 4; i++) {
        gUnk_0203AD1C[i] = colour ? colour[i] : KATAM_OWN_COLOUR;
        sub_08002C98(i, &room[i], &b[i], pos[i]);
        if (player_mask >> i & 1) {
            people = i + 1;
            if (host == 0xFF)
                host = i;
        }
    }
    gRngVal = seed;
    sub_08031C70(1); // clear the link state ...
    sub_08031CD4();  // ... and mark it running
    gUnk_0203AD24 = host;
    gUnk_0203AD10 = 2;
    *(vu16 *)REG_ADDR_SIOCNT = local_slot << 4; // where the game looks up its own slot
    sub_080332BC(people, 0, room, pos[0], b);
    *(vu16 *)REG_ADDR_SIOCNT = 0;
}

// Buttons of all players, where the game keeps what came over the cable. It reads every slot
// below gNumHumanPlayers from here, so a slot played by the CPU gets the buttons its CPU
// controller chose in the last frame.
static void SetSlotKeys(const uint16_t *keys, uint8_t cpu_mask)
{
    u8 i;

    cpu_mask |= ~gKatam.player_mask;
    for (i = 0; i < gNumHumanPlayers; i++) {
        u16 prev = gUnk_020382D0.unk8[0][i], now = keys[i] & KATAM_KEYS;

        if (cpu_mask >> i & 1) {
            if (!(gKatam.ai_slots >> i & 1)) {
                u16 at = gCurLevelInfo[i].currentRoom;

                gKatam.ai_slots |= 1 << i;
                sub_0800ECAC(i, at == 0xFFFF ? 0x321 : at, 0x321);
            }
            now = gUnk_02038590[i].unk9E;
        }
        gUnk_020382D0.unk8[0][i] = now;
        gUnk_020382D0.unk8[1][i] = now & ~prev;
        gUnk_020382D0.unk8[2][i] = prev & ~now;
    }
    gUnk_020382D0.unk0++;
}

// Called by the game, see SESSION_EDITS in tools/portify.py.
void PortSessionOver(void)
{
    gKatam.over = gKatam.online;
}

void PortTitle(void)
{
    gKatam.over = gKatam.online || gKatam.menu || gKatam.room;
}

u8 PortMenuLeft(void)
{
    if (gKatam.menu)
        gKatam.over = TRUE;
    return gKatam.menu;
}

u8 PortMenuRow(void)
{
    return gKatam.menu && !gKatam.menu_begun ? 0 : 2;
}

u16 PortPressedKeys(void)
{
    u16 keys = 0, i;

    if (!gKatam.online)
        return gPressedKeys;
    for (i = 0; i < gNumHumanPlayers; i++)
        if (!(gPortCpuSlots >> i & 1))
            keys |= gUnk_020382D0.unk8[1][i];
    return keys;
}

uint8_t KatamSessionOver(void)
{
    return gKatam.over;
}

void KatamFrame(const uint16_t keys[KATAM_PLAYERS], uint8_t cpu_mask, uint32_t flags)
{
    // From the snapshot, so it is the same on every console and in every replay.
    gPortSession = gKatam.online;
    gPortCpuSlots = gKatam.online ? cpu_mask | ~gKatam.player_mask : 0;
    gPortStopSearch = gKatam.online && !gKatamOriginalSearch;
    // In a session the game must not see the local buttons on their own: any use of them
    // would make this console differ from the others.
    KatamLatchKeys(gKatam.online ? 0 : keys[0]);
    if (gKatam.online)
        SetSlotKeys(keys, cpu_mask);
    // HBlank transfers and line interrupts always run; only the pixels are optional, and in ppu_wide_game.c the list of
    // sprites for them.
    PortSetRenderEnabled(!(flags & KATAM_NO_VIDEO));
    KatamGameLoopOnce();
    if (gKatam.online && gKatam.frame % 8 == 0 && !gInGameInterludeTask) // no menus with sprites of the local view
        PortSweep(0);
    if (gKatam.room && !gKatam.over)
        RoomFrame();
    PortVBlankEnd();
    PortRenderFrame();
    gKatam.frame++;
}

// --- snapshot ---

static const struct { uintptr_t base; u32 size; } sRam[] = {
    { GBA_EWRAM_BASE, GBA_EWRAM_SIZE }, { GBA_IWRAM_BASE, GBA_IWRAM_SIZE },
    { GBA_IO_BASE, GBA_IO_SIZE },       { GBA_PLTT_BASE, GBA_PLTT_SIZE },
    { GBA_VRAM_BASE, GBA_VRAM_SIZE },   { GBA_OAM_BASE, GBA_OAM_SIZE },
    { GBA_SRAM_BASE, GBA_SRAM_SIZE },
};

uint32_t KatamStateSize(void)
{
    u32 n = sizeof gKatam + PortDmaStateSize() + PortFrameStateSize() + PortPpuStateSize(), i;

    for (i = 0; i < sizeof sRam / sizeof *sRam; i++)
        n += sRam[i].size;
    return n;
}

void KatamStateSave(void *dst)
{
    u8 *p = dst;
    u32 i;

    for (i = 0; i < sizeof sRam / sizeof *sRam; i++, p += sRam[i - 1].size)
        memcpy(p, (void *)sRam[i].base, sRam[i].size);
    memcpy(p, &gKatam, sizeof gKatam);
    PortDmaStateSave(p += sizeof gKatam);
    PortFrameStateSave(p += PortDmaStateSize());
    PortPpuStateSave(p += PortFrameStateSize());
}

void KatamStateLoad(const void *src)
{
    const u8 *p = src;
    u32 i;

    for (i = 0; i < sizeof sRam / sizeof *sRam; i++, p += sRam[i - 1].size)
        memcpy((void *)sRam[i].base, p, sRam[i].size);
    memcpy(&gKatam, p, sizeof gKatam);
    PortDmaStateLoad(p += sizeof gKatam);
    PortFrameStateLoad(p += PortDmaStateSize());
    PortPpuStateLoad(p += PortFrameStateSize());
}
