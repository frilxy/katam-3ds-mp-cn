#!/usr/bin/env python3
"""
portify.py -- turn the KATAM decompilation's agbcc-targeted C into C that a
modern compiler will accept for a non-ARM target (wasm32).

The decomp is written to make `agbcc` emit byte-identical ARM code.  That goal
pulls in constructs that only exist to steer that specific compiler:

  * hard register pins   register s32 x asm("r0");
  * codegen barriers     asm(""); asm("" : "+r"(v)); asm("":::"memory");
  * NAKED asm wrappers   NAKED f(void) { asm(".include \"asm/nonmatching/f.inc\""); }
  * a few real inline asm statements (8 sites)

None of it compiles for wasm.  All of it is mechanical to remove, and none of
it changes program semantics -- the pins and barriers exist to influence
register allocation and scheduling, not behaviour.

This script never edits the decomp in place.  It copies the tree and rewrites
the copy, so the port can track upstream by re-running the copy.
"""

import os
import argparse
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import draw_order  # noqa: E402
import gba_reads  # noqa: E402
import rom_tables
import cxxify
import narrow32

# ---------------------------------------------------------------------------
# transforms
# ---------------------------------------------------------------------------

# A hard register pin is an ` asm("r4")` suffix on a declarator.  Removing just
# the suffix handles every form the decomp uses, including several declarators
# pinned in one declaration:
#     register s32 r0 asm("r0"), r4 asm("r4");
#     register struct Foo *p asm("r8") = q;
#     register const s32 *c asm("ip") = gTable;
# The `register` keyword itself is left alone -- it is standard C.
RE_REG_PIN = re.compile(
    r'\s*\basm\s*\(\s*"(?:r\d+|sl|sb|ip|fp|sp|lr)"\s*\)(?=\s*[,;=])')

# whole inline-asm statements
RE_ASM_STMT = re.compile(r'\b(?:__asm__|asm)\s*(?:__volatile__|volatile)?\s*\((?P<body>(?:[^()"]|"(?:[^"\\]|\\.)*"|\((?:[^()"]|"(?:[^"\\]|\\.)*")*\))*)\)\s*;')

RE_OUT_CONSTRAINT = re.compile(r'"[=+][^"]*"\s*\(\s*([^)]+?)\s*\)')
RE_IN_OPERAND = re.compile(r'"r"\s*\(\s*([^)]+?)\s*\)')

# NAKED f(args) { asm(".include ..."); }
RE_NAKED_WRAPPER = re.compile(
    r'NAKED\s+(?P<ret>[A-Za-z_][\w\s\*]*?)\s+(?P<name>\w+)\s*\((?P<args>[^)]*)\)\s*\{'
    r'\s*asm\s*\(\s*"\.include[^;]*?;\s*\}',
    re.S)


# Files the port replaces wholesale rather than compiles.  Each one is a driver
# for hardware the port does not have; the platform layer supplies the same
# symbols.  Keeping them out of the build is what lets the port ignore the
# sound engine entirely.
REPLACED_FILES = {
    # m4a.c is *not* here: the sound driver's C half compiles as written, with
    # the four patches in M4A_PATCHES below.  What has no C anywhere is
    # asm/m4a_asm.s -- the sequencer and the mixer -- and that is
    # platform/m4a_mixer.c.
    #
    # m4a_tables.c stays out because every table in it is already reachable.
    # Six are pure data sitting in the ROM the player supplied, and
    # tools/gen_rom_data.py already emits address macros for them
    # (gScaleTable, gFreqTable, gPcmSamplesPerVBlankTable, gCgbScaleTable,
    # gCgbFreqTable, gNoiseTable, gCgb3Vol).  Compiling the C copies as well
    # would collide with those macros for no gain.  The three that hold
    # function pointers -- gMPlayJumpTableTemplate, gXcmdTable and, in the same
    # spirit, gClockTable -- cannot come from ROM at all, because a ROM entry
    # is an ARM code address and calling one in wasm is out of bounds; they are
    # rebuilt in C in platform/m4a_mixer.c.
    'm4a_tables.c': 'MP2K tables -- data comes from ROM, function tables from '
                    'platform/m4a_mixer.c',
    'multi_boot.c': 'link-cable multiboot -- hand-written ARM asm, stubbed',
    'agb_sram.c':   'SRAM library -- calls its own machine code copied into a '
                    'stack buffer; replaced by platform/sram.c',
}

# Files whose `#else` (NONMATCHING) branch does not compile.  Nothing in the
# decomp's own workflow ever builds those branches, so they rot quietly; this
# one references a variable that only the matching branch declares.  For these
# files the port takes the matching branch instead, which is equivalent C.
# Under CHECK_POINTERS the destructor call in TaskDestroy is routed through
# platform/checks.c, which knows every destructor the game installs and can
# therefore say whether a bad pointer is a mistyped function or a corrupted
# task.  The message wasm gives conflates the two.
TASK_DTOR_CALL = 'task->dtor(task);'
TASK_DTOR_CHECKED = ('''#ifdef PORT_CHECK_POINTERS
                PortCallDtor(task);
#else
                task->dtor(task);
#endif''')

UNDEF_NONMATCHING = {
    'cookin.c': 'NONMATCHING branch uses `obj`, declared only in the other branch',
}

# Local prototypes that disagree with the real definition.  On ARM a wrong
# return type is harmless -- the value sits in r0 and the caller ignores it --
# so these went unnoticed.  wasm validates signatures, and a mismatch links to
# a stub that traps the moment it is called, so each one has to be corrected.
# Casts of a function to a different function-pointer type.  Faithful on ARM,
# where the extra argument sits unread in r0; a trap in wasm, which checks the
# callee's type at every indirect call.  Each is redirected to an adapter in
# platform/adapters.c that has the signature the call site expects.
FNPTR_CASTS = {}     # fixed upstream; tools/check_fnptrs.py finds new ones

# Reads through a pointer built from a field that is not initialised yet.  On
# ARM these land on an address the GBA does not decode, which returns open bus
# and costs nothing -- and in each case here the value is discarded before it
# reaches the screen.  WebAssembly has no open bus: the address is outside
# linear memory and the load traps.
#
# Each read is redirected through a helper in platform/adapters.c that checks
# the pointer before following it.  The helpers carry the full reasoning, and
# docs/DECOMP-REQUESTS.md asks the decompilation for a guard so the port does
# not have to patch the text.
WILD_READS = {
    'hud.c': (
        [('gUnk_08D6CD0C[gKirbys[gLocalPlayerId].base.roomId]->unk46',
          'PortRoomTilesetIndex(gKirbys[gLocalPlayerId].base.roomId)')],
        'u16 PortRoomTilesetIndex(u16 roomId);\n',
    ),
}

# Dereferences of a pointer that is still null.
#
# These are a different animal from WILD_READS above.  A wild read follows a
# garbage address and lands somewhere undecoded; these follow *zero*, and on
# the GBA address 0x00000002 is the BIOS ROM -- a real, readable address.  The
# hardware returns open bus for a read from outside the BIOS, the value is
# compared against something it cannot equal, and the branch is not taken.
#
# WebAssembly does not trap on this either: address 2 is ordinary low linear
# memory and reads as zero, so the port has been running these all along
# without noticing.  A native process is the first host that cannot do it --
# every operating system reserves page zero and refuses to map it (Linux via
# vm.mmap_min_addr, which is 65536 by default; macOS via __PAGEZERO; Windows
# reserves the first 64 KiB outright), so the load is a segfault.
#
# The guard is written to be exactly what the hardware does, not what would be
# tidier: null means "there is no such task", the comparison against open bus
# was never going to match, and the branch was never taken.
#
# docs/DECOMP-REQUESTS.md asks upstream for the guard so the port does not have
# to patch the text.
NULL_DEREFS = {
    'task.c': [(
        """            if (slow->next == gNextTask->prev) {""",
        """            /* PORT: gNextTask is null until the first TasksExec, and
             * CreateLogo builds a task before then.  On hardware this read
             * lands in the BIOS and returns open bus; in wasm it reads zero;
             * natively page zero cannot exist at all.  Either way the branch
             * was never taken, so say so. */
            if (gNextTask != NULL && slow->next == gNextTask->prev) {""",
    )],
}

LOCAL_TASK_POOL = '''/* PORT: tasks that exist on one console only, see SESSION_EDITS. */
struct LocalTask {
    struct Task task;
    u32 used;
    u8 mem[0]; /* 0x58 bytes, or 0xCC in the last NUM_LARGE slots */
};
#define LOCAL_TASKS 0x03006F00
#define NUM_SMALL 28
#define NUM_LARGE 4
#define IS_LOCAL_TASK(t) ((uintptr_t)(t) >= LOCAL_TASKS)
static bool8 sLocalTask; /* only inside PortTaskCreateLocal */
static u8 sLeaveFree; /* and this only inside PortTaskCreateMinor */
/* When all 128 tasks of the original are taken: with several players in different rooms, or with the wide
 * view, there can be more things than it ever had.  They lie between its variables and what was its stack. */
#define MORE_TASKS ((struct Task *)0x03006CC8)
#define NUM_MORE ((LOCAL_TASKS - 0x03006CC8) / sizeof(struct Task))
#define IS_MORE_TASK(t) ((t) >= MORE_TASKS && (t) < MORE_TASKS + NUM_MORE)
#define HAS_MORE (gPortSession || gPortWideView)
void PortError(const char *fmt, ...);

#define LOCAL_SLOT(i) ((struct LocalTask *)(LOCAL_TASKS + (i) * 0x70 + ((i) < NUM_SMALL ? 0 : ((i) - NUM_SMALL) * (0xE4 - 0x70))))
static struct Task *LocalTaskSlot(u32 size)
{
    u32 i, unused = 0;

    if (size > 0xCC)
        return NULL;
    for (i = 0; sLeaveFree && i < NUM_SMALL + NUM_LARGE; i++)
        unused += !LOCAL_SLOT(i)->used;
    if (sLeaveFree && unused <= sLeaveFree)
        return NULL;
    for (i = size > 0x58 ? NUM_SMALL : 0; i < NUM_SMALL + NUM_LARGE; i++) {
        u32 room = i < NUM_SMALL ? 0x70 : 0xE4;
        struct LocalTask *t = LOCAL_SLOT(i);

        if (!t->used) {
            __builtin_memset(t, 0, room);
            t->used = 1;
            return &t->task;
        }
    }
    return NULL;
}

/* The caller fills in what it gets.  In gEmptyTask that is the start of IWRAM, where the game
 * keeps its variables, so a task without a slot gets memory after the pool that nobody uses. */
static struct Task *SpareLocalTask(void)
{
    struct LocalTask *t = (struct LocalTask *)(LOCAL_TASKS + NUM_SMALL * 0x70 + NUM_LARGE * 0xE4);

    __builtin_memset(t, 0, 0xE4);
    t->task.structOffset = (uintptr_t)t->mem;
    return &t->task;
}

static struct Task *MoreTaskSlot(void)
{
    u32 i;

    for (i = 0; i < NUM_MORE; i++)
        if (!MORE_TASKS[i].prev) /* every task in the list has one */
            return __builtin_memset(&MORE_TASKS[i], 0, sizeof(struct Task));
    return NULL;
}

/* And when those are taken too: a task that never runs, with memory of its own, instead of the game's
 * variables at the start of IWRAM.  TaskDestroy leaves it alone, because it is in no list. */
static struct Task *DeadTask(u32 size)
{
    struct Task *t = EwramMalloc(sizeof(struct Task) + size);

    if ((void *)t == ewram_end)
        return size > 0xCC ? &gEmptyTask : SpareLocalTask();
    t->flags = TASK_USE_EWRAM;
    t->structOffset = ((uintptr_t)(t + 1) - EWRAM_START) >> 2;
    return t;
}

#ifdef PORT_STRICT
#define TASK_REFUSED(run, bytes, why) (PortError("[katam-port] " why " task refused: function %u, %u bytes, from task function %u", \
    (unsigned)(uintptr_t)(run), (unsigned)(bytes), gCurTask ? (unsigned)(uintptr_t)gCurTask->main : 0), __builtin_trap())
#else
#define TASK_REFUSED(run, bytes, why) ((void)0)
#endif

void PortLocalTasks(bool8 on)
{
    sLocalTask = on;
}

#undef PortTaskCreateLocal
struct Task *PortTaskCreateLocal(TaskMain main, u16 size, u16 priority, u16 flags, TaskDestructor dtor)
{
    struct Task *t;

    sLocalTask = TRUE;
    t = TaskCreate(main, size, priority, flags, dtor);
    sLocalTask = FALSE;
    return t;
}

/* For effects of which there can be any number, and that leave nothing to put right when they are missing: dust in the wind,
 * stars, the picture in the status bar.  They leave some slots to the others.  A flash that got none would never switch the
 * background on again. */
#undef PortTaskCreateMinor
struct Task *PortTaskCreateMinor(TaskMain main, u16 size, u16 priority, u16 flags, TaskDestructor dtor)
{
    struct Task *t;

    sLeaveFree = 6;
    t = (PortTaskCreateLocal)(main, size, priority, flags, dtor);
    sLeaveFree = 0;
    return t;
}

/* The game keeps pointers to objects that have ended and reads them, sometimes seconds later.
 * What it finds depends on what the heap holds by then.  In a session the struct of an ended task
 * therefore stays allocated as long as a live struct, a Kirby, a CPU controller or a collision list
 * points at it.  The two lowest bits of a heap block's size are free for that: */
#include <stddef.h>
#include "kirby.h"
#include "data.h"
#include "malloc_ewram.h"
#include "hud.h"
#define KEPT 1       /* its task has ended */
#define KEPT_OBJECT 2 /* it starts with a struct ObjectBase */
#define MAX_KEPT 64
#define IS_OBJECT(t) ((t)->main == ObjectMain || (t)->dtor == ObjectDestroy || (t)->dtor == ObjectBaseDestroy)
void ObjectDestroy(struct Task *);
void ObjectBaseDestroy(struct Task *);
void ObjectMain(void);
static void IwramFree(void *);

static bool8 KeepStruct(struct Task *task)
{
    u32 bits = IS_OBJECT(task) ? KEPT | KEPT_OBJECT : KEPT;

    if (!gPortSession)
        return FALSE;
    if (task->flags & TASK_USE_EWRAM) {
        void *p = task->structOffset + (u32 *)EWRAM_START;

        if (p == ewram_end)
            return FALSE;
        ((struct EwramNode *)p - 1)->state |= bits;
    } else {
        ((struct IwramNode *)(task->structOffset + (uintptr_t)IWRAM_START) - 1)->state |= bits;
    }
    return TRUE;
}

static struct KeptBlock {
    u32 p, bytes, bits;
} sKept[MAX_KEPT]; /* only used inside PortSweep */
static u32 sNumKept, sKeptLow, sKeptSpan;
static u8 sHeld[MAX_KEPT], sHeldList[MAX_KEPT];
static u32 sNumHeld;

static void FindHolder(u32 p)
{
    u32 i;

    if (p - sKeptLow > sKeptSpan)
        return;
    for (i = 0; i < sNumKept; i++)
        if (sKept[i].p == p && !sHeld[i]) {
            sHeld[i] = 1;
            sHeldList[sNumHeld++] = i;
        }
}

/* Sprites belong to the local view, and two of their numbers together can look like an address:
 * layer and timer, or x and y.  Those of objects and Kirbys are left out by their place, others by
 * their look; and no block lies as low as such numbers go (KatamStartSession). */
static bool8 InSprite(const u32 *word, const u32 *from, const u32 *end)
{
    u32 i;

    for (i = 0; i < sizeof(struct Sprite) / 4; i++) {
        const struct Sprite *s = (const struct Sprite *)(word - i);

        if (word - i < from || word - i + sizeof(struct Sprite) / 4 > end)
            continue;
        if (s->unk14 & ~0x7C0) /* no layer, so these are counters and pointers of something else */
            continue;
        if (s->tilesVram >> 24 == 6 || (!s->tilesVram && s->animId && s->animId == s->unk18 && s->variant == s->unk1B))
            return TRUE;
    }
    return FALSE;
}

static void FindHolders(u32 from, u32 bytes)
{
    const u32 *p = (const u32 *)(uintptr_t)from, *end = p + bytes / 4;

    for (; p < end; p++)
        if (*p - sKeptLow <= sKeptSpan && !InSprite(p, (const u32 *)(uintptr_t)from, end))
            FindHolder(*p);
}

static void FindHoldersInObject(u32 p, u32 bytes)
{
    const struct ObjectBase *o = (const struct ObjectBase *)(uintptr_t)p;

    if (o->header.kind == 3) { /* struct EffectObject */
        FindHolders(p + 0x34, bytes - 0x34);
        return;
    }
    FindHolder((u32)(uintptr_t)o->unk6C);
    FindHolder((u32)(uintptr_t)o->parent);
    FindHolder((u32)(uintptr_t)o->unk74);
    if (o->header.kind == 0) { /* struct Kirby */
        FindHolders(p + offsetof(struct Kirby, task), bytes - offsetof(struct Kirby, task));
        return;
    }
    if (bytes > sizeof *o)
        FindHolders(p + sizeof *o, bytes - sizeof *o);
}

static void CollectKept(void)
{
    struct EwramNode *e;
    struct IwramNode *n;

#define BLOCK(node) do { \\
        if ((node)->state < 0 && (node)->state & KEPT && sNumKept < MAX_KEPT) \\
            sKept[sNumKept++] = (struct KeptBlock){ (u32)(uintptr_t)(node)->space, \\
                -((node)->state & ~3) - sizeof *(node), (node)->state & 3 }; \\
    } while (0)
    for (e = (struct EwramNode *)gEwramHeap; e; e = e->next)
        BLOCK(e);
    for (n = (struct IwramNode *)gIwramHeap; (uintptr_t)n != IWRAM_START; n = (struct IwramNode *)(uintptr_t)(IWRAM_START + n->next))
        BLOCK(n);
#undef BLOCK
}

static void LookInTasks(void)
{
    struct Task *t;

    for (t = gTaskPtrs[0]; (uintptr_t)t != IWRAM_START; t = (struct Task *)(uintptr_t)(IWRAM_START + t->next)) {
        u32 p, bytes;

        /* the display on the screen's edge belongs to the local view */
        if (IS_LOCAL_TASK(t) || t == gGameplayHudTask || !t->structOffset)
            continue;
        if (t->flags & TASK_USE_EWRAM) {
            p = (u32)(uintptr_t)(t->structOffset + (u32 *)EWRAM_START);
            if ((void *)(uintptr_t)p == ewram_end)
                continue;
            bytes = -((struct EwramNode *)(uintptr_t)p - 1)->state - sizeof(struct EwramNode);
        } else {
            p = t->structOffset + (uintptr_t)IWRAM_START;
            bytes = -((struct IwramNode *)(uintptr_t)p - 1)->state - sizeof(struct IwramNode);
        }
        if (IS_OBJECT(t))
            FindHoldersInObject(p, bytes);
        else
            FindHolders(p, bytes);
    }
}

static void FreeKept(const struct KeptBlock *k)
{
    if (k->p < IWRAM_START) {
        ((struct EwramNode *)(uintptr_t)k->p - 1)->state &= ~3;
        EwramFree((void *)(uintptr_t)k->p);
    } else {
        ((struct IwramNode *)(uintptr_t)k->p - 1)->state &= ~3;
        IwramFree((void *)(uintptr_t)k->p);
    }
}

/* Frees the kept structs that nobody points at any more, or all of them. */
bool8 PortSweep(bool8 all)
{
    u32 i, j, high = 0;

    sNumKept = sNumHeld = 0;
    CollectKept();
    if (!sNumKept)
        return FALSE;
    sKeptLow = ~0u;
    for (i = 0; i < sNumKept; i++) {
        sHeld[i] = 0;
        if (sKept[i].p < sKeptLow)
            sKeptLow = sKept[i].p;
        if (sKept[i].p > high)
            high = sKept[i].p;
    }
    sKeptSpan = high - sKeptLow;
    if (!all) {
        LookInTasks();
        for (i = 0; i < 4; i++)
            FindHoldersInObject((u32)(uintptr_t)&gKirbys[i], sizeof(struct Kirby));
        FindHolders((u32)(uintptr_t)gUnk_02038590, sizeof gUnk_02038590);
        for (i = 0; i < 4; i++) {
            for (j = 0; j < 0x3F && gUnk_02022F50[i * 0x40 + j]; j++)
                ;
            FindHolders((u32)(uintptr_t)&gUnk_02022F50[i * 0x40], j * 4);
        }
        for (i = 0; i < sNumHeld; i++) /* an ended one can lead to another */
            if (sKept[sHeldList[i]].bits & KEPT_OBJECT)
                FindHoldersInObject(sKept[sHeldList[i]].p, sKept[sHeldList[i]].bytes);
            else
                FindHolders(sKept[sHeldList[i]].p, sKept[sHeldList[i]].bytes);
    }
    for (i = 0; i < sNumKept; i++) {
        if (!sHeld[i])
            FreeKept(&sKept[i]);
        else if (sKept[i].bits & KEPT_OBJECT) { /* say that it has ended; not every way out does */
            struct ObjectBase *o = (struct ObjectBase *)(uintptr_t)sKept[i].p;

            if (o->header.kind == 3)
                ((struct EffectObject *)o)->flags |= 0x1000;
            else
                o->flags |= 0x1000;
        }
    }
    /* nothing of this is state */
    __builtin_memset(sKept, 0, sizeof sKept);
    __builtin_memset(sHeld, 0, sizeof sHeld);
    __builtin_memset(sHeldList, 0, sizeof sHeldList);
    sNumKept = sNumHeld = sKeptLow = sKeptSpan = 0;
    return TRUE;
}

'''

# Edits that rollback play over a network needs.  (old, new) pairs per source
# file; every pair must match exactly once.
SESSION_EDITS = {
    'main.c': [
        ("void GameLoop(void) {\n    while (1) {",
         "void GameLoop(void) {\n    while (PORT_LOOP_AGAIN) {"),
    ],
    # Two consoles with different views must keep identical heaps: the game
    # leaves some fields of a new object unset and reads them, so what an
    # allocation held before can reach the simulation.
    #   - New allocations are cleared.
    #   - Tasks that only exist where their object is on screen come from a
    #     pool of their own, in the part of IWRAM that was the stack.
    'malloc_ewram.c': [
        ("                    node->state = -count; // busy\n                    return node->space;\n                }\n\n",
         "                    node->state = -count; // busy\n                    return __builtin_memset(node->space, 0, count - sizeof(struct EwramNode));\n                }\n\n"),
        ("                    node->next = addr;\n                    node->state = -count; // busy\n                    return node->space;",
         "                    node->next = addr;\n                    node->state = -count; // busy\n                    return __builtin_memset(node->space, 0, count - sizeof(struct EwramNode));"),
        ("            if (!node->next)\n                return ewram_end;",
         "            if (!node->next)\n                return gPortSession && PortSweep(1) ? EwramMalloc(req) : ewram_end;"),
    ],
    'task.c': [
        ("            cur->state = -size;\n            return cur->space;",
         "            cur->state = -size;\n            return __builtin_memset(cur->space, 0, size - sizeof(struct IwramNode));"),
        ("struct Task* TaskCreate(TaskMain taskMain,", LOCAL_TASK_POOL + "struct Task* TaskCreate(TaskMain taskMain,"),
        ("    if (gNumTasks < MAX_TASK_NUM) {\n        struct Task* nextSlot",
         "    if (sLocalTask) {\n        task = LocalTaskSlot(structSize);\n    }\n    else if (gNumTasks < MAX_TASK_NUM) {\n        struct Task* nextSlot"),
        ("    if (task == NULL) {\n        return &gEmptyTask;",
         "    if (task == NULL && !sLocalTask && HAS_MORE)\n        task = MoreTaskSlot();\n"
         "    if (task == NULL) {\n        if (sLocalTask) {\n            if (!sLeaveFree)\n                TASK_REFUSED(taskMain, structSize, \"local\");\n            return SpareLocalTask();\n        }\n        TASK_REFUSED(taskMain, structSize, \"shared\");\n        return HAS_MORE ? DeadTask(structSize) : &gEmptyTask;"),
        ("            gTaskPtrs[--gNumTasks] = task;", "            if (!IS_MORE_TASK(task))\n                gTaskPtrs[--gNumTasks] = task;"),
        ("    if (flags & TASK_USE_EWRAM) {\n        if (structSize == 0) {",
         "    if (sLocalTask) {\n        task->flags &= ~TASK_USE_EWRAM;\n        task->structOffset = (uintptr_t)((struct LocalTask *)task)->mem;\n    }\n    else if (flags & TASK_USE_EWRAM) {\n        if (structSize == 0) {"),
        ("            if (task->structOffset != 0) {\n",
         "            if (IS_LOCAL_TASK(task)) {\n                ((struct LocalTask *)task)->used = 0;\n                return;\n            }\n            if (task->structOffset != 0 && !KeepStruct(task)) {\n"),
    ],
    'code_080023A4.c': [
        # Room 919: the scroll of the wall and the end of the fight belong to all players, so in
        # a session they follow every player who is there; gUnk_03000000 moves once per frame.
        # Room 918: the local view stops the scrolling of its backgrounds.  Bit 3 of the same word is an ability
        # that holds the level bounds; in a session it has to stay, as it does on the other consoles.
        ("        case 918:\n            if (!arg1) break;\n\n            gCurLevelInfo[playerId].unk8 = 7;",
         "        case 918:\n            if (gPortSession) gCurLevelInfo[playerId].unk0 = 0;\n            if (!arg1) break;\n\n            gCurLevelInfo[playerId].unk8 = 7 | (gPortSession ? gCurLevelInfo[playerId].unk8 & 8 : 0);"),
        ("        gCurLevelInfo[sub_08002374()].unk8 = 7;",
         "        gCurLevelInfo[sub_08002374()].unk8 = 7 | (gPortSession ? gCurLevelInfo[sub_08002374()].unk8 & 8 : 0);"),
        ("            s32 var3, var4;\n\n            if (!arg1) break;\n",
         "            s32 var3, var4;\n            u8 first;\n\n            if (!arg1 && !gPortSession) break;\n"
         "            for (first = 0; gPortSession && first < playerId && gCurLevelInfo[first].currentRoom != 919; first++)\n                ;\n"
         "            if (!gPortSession) first = playerId;\n"),
        ("                if (var5 > gUnk_03000000) {\n                    var5 -= gUnk_03000000;\n                    if (var5 > 0x100) var5 = 0x100;\n",
         "                if (var5 > gUnk_03000000 || first != playerId) {\n                    var5 -= gUnk_03000000;\n                    if (var5 > 0x100) var5 = 0x100;\n                    if (first != playerId) {\n                        var5 = 0;\n                        if (gUnk_0203AD10 & 0x40) levelInfo1->unkBA = 0;\n                    }\n"),
        ("                    gDispCnt &= ~DISPCNT_BG1_ON;\n                }\n                else {\n                    gUnk_0203AD10 |= 0x40;",
         "                    if (arg1) gDispCnt &= ~DISPCNT_BG1_ON;\n                }\n                else {\n                    gUnk_0203AD10 |= 0x40;"),
        ("    if (playerId == gLocalPlayerId) {\n        if (levelInfo->currentRoom == 801",
         "    if (gPortSession)\n        levelInfo->unk65C = gUnk_02023518[levelInfo->unk65E];\n    if (playerId == gLocalPlayerId) {\n        if (levelInfo->currentRoom == 801"),
    ],
    # In a room that stands still an object is only drawn, but that also runs its animation at speed
    # 0: a new animation starts, or one that is due takes its next step.  Without this the views
    # end up with animations of different ages, and the game waits for animations to end.
    # Screens of the ending and the game over that read the buttons of their own console: in a session
    # those of all players, so that every console goes on in the same frame.
    'code_080257A8.c': [
        ("gPressedKeys", "PortPressedKeys()", 2),
    ],
    'code_0802B4A8.c': [
        ("gPressedKeys", "PortPressedKeys()"),
    ],
    # Where play ends for good: the file menu and the title screen. From KatamStartMenu() on also the page with the
    # three files, which is then left before it draws anything; and that page of the file menu which comes after the
    # collection room is then the first one, with the first row chosen.
    'code_08138D64.c': [
        ("    m4aSongNumStartOrChange(MUS_MENU);\n    t = TaskCreate(sub_08141E74,",
         "    PortSessionOver();\n    m4aSongNumStartOrChange(MUS_MENU);\n    t = TaskCreate(sub_08141E74,"),
        ("    sub_08139368(a1);\n    a1->unk0 = a1->unk1;\n    a1->unk1 = 1;",
         "    if (PortMenuLeft()) return;\n    sub_08139368(a1);\n    a1->unk0 = a1->unk1;\n    a1->unk1 = 1;"),
        ("    var->unk3A4 = var->unk3A5 = 2;", "    var->unk3A4 = var->unk3A5 = PortMenuRow();"),
        ("    a1->unk3A4 = 2;\n    {\n", "    {\n"),
        ("        idx = gUnk_08385C14[gLanguage][3];\n        ptr = gUnk_082D7850[idx];\n        tileset = ptr->tileset;\n"
         "        tilemap = ptr->tilemap;\n        height = ptr->height;\n        vram = (u16 *)0x600FD40;\n"
         "        LZ77UnCompVram(tileset, (u16 *)0x6000000);\n        for (i = 0; i < height; ++i)\n"
         "            CpuCopy16(tilemap + i * 0x1E, vram + i * 0x20, 0x20 * sizeof(u16));\n    }\n"
         "    DmaCopy16(3, a1->unk9DA, gBgPalette, 0x120);\n    gMainFlags |= MAIN_FLAG_BG_PALETTE_SYNC_ENABLE;\n"
         "    gBgScrollRegs[0][1] = 0x18;",
         "        idx = gUnk_08385C14[gLanguage][a1->unk3A4 + 1];\n        ptr = gUnk_082D7850[idx];\n        tileset = ptr->tileset;\n"
         "        tilemap = ptr->tilemap;\n        height = ptr->height;\n        vram = (u16 *)0x600FD40;\n"
         "        LZ77UnCompVram(tileset, (u16 *)0x6000000);\n        for (i = 0; i < height; ++i)\n"
         "            CpuCopy16(tilemap + i * 0x1E, vram + i * 0x20, 0x20 * sizeof(u16));\n    }\n"
         "    DmaCopy16(3, a1->unk9DA, gBgPalette, 0x120);\n    gMainFlags |= MAIN_FLAG_BG_PALETTE_SYNC_ENABLE;\n"
         "    gBgScrollRegs[0][1] = 0x18;"),
        ("    a1->unk28C.y = 0x3A;", "    a1->unk28C.y = gUnk_0838650A[a1->unk3A4];"),
    ],
    'title_screen.c': [
        ("    struct TitleStruct* title;\n    gDispCnt = ", "    struct TitleStruct* title;\n    PortTitle();\n    gDispCnt = "),
    ],
    'code_0814EBE4.c': [
        ("(gPressedKeys & ", "(PortPressedKeys() & "),
    ],
    # Screens that wait for one player's buttons, when that player has left: the pause menu closes, a Kirby
    # without lives does not call for help but starts again, and a waiting call is hung up.
    'pause_help.c': [
        ("if (gPauseMenus[gUnk_0203AD50].pressedKeys & (B_BUTTON | START_BUTTON) && !(",
         "if ((gPauseMenus[gUnk_0203AD50].pressedKeys & (B_BUTTON | START_BUTTON) || gPortCpuSlots >> gUnk_0203AD50 & 1) && !("),
    ],
    'kirby.c': [
        ("    kirby->base.flags |= 0x400;\n    if (kirby->unk11E & 0xC0)\n",
         "    kirby->base.flags |= 0x400;\n    if (gPortCpuSlots >> kirby->base.unk56 & 1)\n    {\n        sub_0805BF2C(kirby);\n        return;\n    }\n    if (kirby->unk11E & 0xC0)\n"),
        ("    if (kirby->idleTimer > 60\n        || !(gRoomProps[kirby->base.roomId].priorityFlags & 8))\n    {\n        if (kirby->unk11A & 2\n",
         "    if (kirby->idleTimer > 60\n        || !(gRoomProps[kirby->base.roomId].priorityFlags & 8))\n    {\n        if (kirby->unk11A & 2 || gPortCpuSlots >> kirby->base.unk56 & 1\n"),
        ("    if (sprite->tilesVram\n        && (sprite->animId || !r8->header.kind)\n",
         "    if (gPortSession && (sprite->animId || !r8->header.kind) && !(r8->flags & 0x400)\n"
         "        && !(sprite->tilesVram && gKirbys[gLocalPlayerId].base.roomId == r8->roomId))\n"
         "        PORT_STILL_FRAME(sprite);\n"
         "    if (sprite->tilesVram\n        && (sprite->animId || !r8->header.kind)\n", 2),
        ("    if (r8->sprite.tilesVram && !(r8->flags & 0x400)\n",
         "    if (gPortSession && !(r8->flags & 0x400)\n"
         "        && !(sprite->tilesVram && gKirbys[gLocalPlayerId].base.roomId == r8->roomId))\n"
         "        PORT_STILL_FRAME(sprite);\n"
         "    if (r8->sprite.tilesVram && !(r8->flags & 0x400)\n"),
    ],
    'soarar.c': [
        # A hitbox alone has no type; the byte read for it belongs to the next heap block.
        ("        if (!ObjType5ETo6C(other)) {", "        if ((gPortSession && a2->kind != 1) || !ObjType5ETo6C(other)) {"),
    ],
    'object.c': [
        ("    if (r8->base.sprite.tilesVram && !(r8->base.flags & 0x400)\n",
         "    if (gPortSession && !(r8->base.flags & 0x400)\n"
         "        && !(r7->tilesVram && gKirbys[gLocalPlayerId].base.roomId == r8->base.roomId))\n"
         "        PORT_STILL_FRAME(r7);\n"
         "    if (r8->base.sprite.tilesVram && !(r8->base.flags & 0x400)\n"),
    ],
    'dark_mind.c': [
        ("        if (gKirbys[gLocalPlayerId].base.roomId == r7->unk0.base.roomId)\n            gCurLevelInfo[gLocalPlayerId].unk0 = 1;\n",
         "        for (i = 0; gPortSession && i < gNumKirbys; i++)\n            if (gKirbys[i].base.roomId == r7->unk0.base.roomId)\n                gCurLevelInfo[i].unk0 = 1;\n"
         "        if (gKirbys[gLocalPlayerId].base.roomId == r7->unk0.base.roomId)\n            gCurLevelInfo[gLocalPlayerId].unk0 = 1;\n"),
    ],
    'warp_star.c': [
        ("TaskCreate(sub_0800DAD8,", "PortTaskCreateLocal(sub_0800DAD8,"),
    ],
    'ability_objects.c': [
        ("TaskCreate(sub_080AA108,", "PortTaskCreateMinor(sub_080AA108,"),
    ],
    'code_0806F780.c': [
        ("TaskCreate(sub_08087F98,", "PortTaskCreateMinor(sub_08087F98,"),
        ("TaskCreate(sub_08085834,", "PortTaskCreateLocal(sub_08085834,"),
        ("TaskCreate(sub_08086194,", "PortTaskCreateLocal(sub_08086194,"),
        ("TaskCreate(sub_08085E60, sizeof(struct Unk_08085CE8),", "PortTaskCreateLocal(sub_08085E60, sizeof(struct Unk_08085CE8),"),
        ("TaskCreate(sub_08085E60, sizeof(struct Object7),", "PortTaskCreateLocal(sub_08085E60, sizeof(struct Object7),"),
        ("TaskCreate(sub_080979E0,", "PortTaskCreateMinor(sub_080979E0,"),
        # Asks if the tiles are Kirby's own.  An effect out of the local view has none yet.
        ("        if (effectObject->sprite.tilesVram < 0x6012000) {",
         "        if (effectObject->sprite.tilesVram < 0x6012000 && !(gPortSession && !effectObject->sprite.tilesVram)) {"),
        ("        if (effectObject->sprite.tilesVram >= 0x6012000\n",
         "        if (effectObject->sprite.tilesVram >= 0x6012000 || (gPortSession && !effectObject->sprite.tilesVram)\n"),
        # The parent can be another effect, whose struct ends before the player's number.
        ("            effectObject->parent = NULL;\n            kirby2 = NULL;\n        }\n        if (kirby2 != NULL) {\n"
         "            if (Macro_0810B1F4(&kirby2->base) && !(effectObject->flags & 0x2000)) {\n"
         "                EffectObjectDisplaySprite(effectObject);\n                return;\n            }\n"
         "        } else {\n            KirbySomething(effectObject);\n        }\n        Macro_0809E55C(effectObject);\n"
         "        if (++effectObject->unk4 > 0xA)",
         "            effectObject->parent = NULL;\n            kirby2 = NULL;\n        }\n        if (kirby2 != NULL && !(gPortSession && kirby2->base.header.kind == 3)) {\n"
         "            if (Macro_0810B1F4(&kirby2->base) && !(effectObject->flags & 0x2000)) {\n"
         "                EffectObjectDisplaySprite(effectObject);\n                return;\n            }\n"
         "        } else {\n            KirbySomething(effectObject);\n        }\n        Macro_0809E55C(effectObject);\n"
         "        if (++effectObject->unk4 > 0xA)"),
        ("        if (gLocalPlayerId != kirby->base.unk56) {\n            struct EffectObject *v9 = CreateEffectObject(&kirby->base, 0, 0x292, 0);\n",
         "        if (gLocalPlayerId != kirby->base.unk56) {\n            struct EffectObject *v9 = (PortLocalTasks(TRUE), CreateEffectObject(&kirby->base, 0, 0x292, 0));\n            PortLocalTasks(FALSE);\n"),
    ],
}

# Transfers written by poking the DMA registers directly instead of going
# through the DmaSet macro.
#
# The port emulates DMA in software: PortDmaSet does the copy, and DmaSet is
# redirected to it.  A raw store to 0x040000D4 therefore moves nothing at all --
# it lands in the IO shadow and returns.  There is no way to trap it, because
# the GBA map is ordinary wasm linear memory with no write hook.
#
# There is exactly one of these in the game, and it is the reason no level
# tilemap was ever written: sub_08153184's scrolling-BG row copy.  It is
# open-coded purely to reach a 95.2% codegen match, and the decompilation left
# the equivalent call in place as a comment on the line above -- that comment is
# what this substitutes back in.  The control word it builds, 0x8000 << 16, is
# DMA_ENABLE | DMA_START_NOW | DMA_16BIT | DMA_SRC_INC | DMA_DEST_INC, which is
# exactly what DmaCopy16 expands to, and the count arithmetic is identical.
# The decompilation now spells it DmaCopy16 itself, so nothing is left here.
RAW_DMA = {}

CODE_IN_RAM = {
    # The link driver's other copy-code-into-RAM-and-call-it trick.
    #
    # MultiSioInit copies the machine code of MultiSioRecvBufChange into an
    # IWRAM buffer so the routine cannot be delayed by a cartridge waitstate,
    # and MultiSioRecvDataCheck then calls the buffer.  agb_sram.c did the same
    # thing and it was the first thing to take this port down after boot: in
    # wasm, code is not addressable as data and a function pointer is a table
    # index, so both the copy and the call are nonsense.
    #
    # The call is inside the game's own C, so unlike the interrupt-table case
    # -- which platform/main.c catches by recognising the buffer's address --
    # there is nowhere for the platform layer to intervene.  Point it at the
    # function instead.  platform/multi_sio_intr.c defines it.
    'multi_sio.c': [(
        "    u32 (*multiSioRecvBufChangeOnRam)(void) = "
        "(u32 (*)(void))gMultiSioRecvFuncBuf;",
        "    /* PORT: was a call through gMultiSioRecvFuncBuf, the IWRAM copy\n"
        "     * of this routine's machine code.  See tools/portify.py. */\n"
        "    u32 (*multiSioRecvBufChangeOnRam)(void) = MultiSioRecvBufChange;",
    )],
}


FNPTR_ADAPTER_DECLS = {}


DECL_FIXES = {
    'code_0802E57C.c': [
        ('void sub_0802F8D8(struct Unk_0802E57C *',
         'void *sub_0802F8D8(struct Unk_0802E57C *'),
        ('void sub_0802FA40(struct Unk_0802E57C *',
         'void *sub_0802FA40(struct Unk_0802E57C *'),
    ],
}


# Every object in the game reaches its own state through TaskGetStructPtr, so
# it is the one place worth range-checking when a bad pointer is trashing
# memory.  Under CHECK_POINTERS the macro is redirected into platform/checks.c;
# otherwise the original text is used unchanged.
TASK_PTR_ORIGINAL = """#define TaskGetStructPtr(taskp) \\
    ((taskp)->flags & TASK_USE_EWRAM \\
    ? (void *)EWRAM_START + ((taskp)->structOffset << 2) \\
    : (void *)IWRAM_START + (taskp)->structOffset)"""

TASK_PTR_CHECKED = """#ifdef PORT_CHECK_POINTERS
struct Task;
void *PortTaskStruct(struct Task *);
#define TaskGetStructPtr(taskp) PortTaskStruct(taskp)
#else
""" + TASK_PTR_ORIGINAL + """
#endif"""


# Save memory is the only thing that pushes the reserved GBA map past the ROM.
# The hardware puts it at 0x0E000000, which leaves an 80 MiB hole between the
# end of the ROM and the start of it -- and the whole map has to be reserved as
# one contiguous wasm memory, so that hole costs 80 MiB of allocation on every
# device that opens the page.  A phone will refuse an allocation a desktop
# shrugs at.
#
# Nothing about 0x0E000000 matters here: no ROM pointer reaches it and the port
# supplies the SRAM routines itself (platform/sram.c).  Moving it to just above
# the 16 MiB ROM shortens the reservation from 272 MiB to 192 MiB.  The address
# is hardcoded in two places besides the header, which is why this is a text
# rewrite rather than a #define.
PORT_SRAM_BASE = 0x09000000

# The sound driver.  src/m4a.c is the outer half of MP2K -- the public API, the
# song/player bookkeeping, the CGB driver, the extended commands -- and all of
# it compiles as written.  Four things in it do not survive the move, and each
# is patched at the narrowest point that works.  The inner half (the sequencer
# and the mixer, asm/m4a_asm.s) has no C anywhere and is platform/m4a_mixer.c.
#
# The same table is applied to gba/m4a.h, where three prototypes disagree with
# what the assembly actually is.  On ARM that never mattered: an argument the
# callee ignores just sits in a register.  wasm checks the type at every
# indirect call, and each of these *is* reached indirectly -- MPlayMain through
# soundInfo->func, SoundMainBTM through gMPlayJumpTable[35], ply_note through
# soundInfo->plynote -- so a wrong prototype is a trap, not a warning.
M4A_PATCHES = {
    'm4a.c': [
        # --- the common_data globals ---------------------------------------
        # Deleted here and redefined as fixed addresses in platform/port/
        # prelude.h; the reasoning is written out there.  The short version is
        # that gMPlayTable in ROM already holds pointers to these objects, so
        # they have to be at the addresses the ROM names or m4aSoundInit and
        # the game's own &gMPlayInfo_1 end up looking at different memory.
        ("""char SoundMainRAM_Buffer[0x400] __attribute__((section(".bss.code"), aligned(4))) = {};

struct SoundInfo gSoundInfo __attribute__((section("common_data"))) = {};
MPlayFunc gMPlayJumpTable[36] __attribute__((section("common_data"))) = {};
struct CgbChannel gCgbChans[4] __attribute__((section("common_data"))) = {};
struct MusicPlayerInfo gMPlayInfo_0 __attribute__((section("common_data"))) = {};
struct MusicPlayerInfo gMPlayInfo_1 __attribute__((section("common_data"))) = {};
struct MusicPlayerInfo gMPlayInfo_2 __attribute__((section("common_data"))) = {};
u8 gMPlayMemAccArea[0x10] __attribute__((section("common_data"))) = {};
struct MusicPlayerInfo gMPlayInfo_3 __attribute__((section("common_data"))) = {};""",
         """/* PORT: gSoundInfo, gMPlayJumpTable, gCgbChans, gMPlayInfo_0..3 and
 * gMPlayMemAccArea are defined as fixed GBA addresses in
 * platform/port/prelude.h -- gMPlayTable in ROM points at them.  The
 * `common_data` section attribute is a linker-script placement with no
 * meaning for wasm-ld either way. */
char SoundMainRAM_Buffer[0x400];

/* gXcmdTable in ROM is twelve ARM code addresses; gen_rom_data.py's macro for
 * it would compile, and calling through it would take the module out.  The
 * real table is rebuilt in C in platform/m4a_mixer.c -- under a different
 * name, because gen_rom_data.py comments out any `extern ... gXcmdTable[];`
 * it finds, including one added here. */
#undef gXcmdTable
extern const XcmdFunc gPortXcmdTable[];
#define gXcmdTable gPortXcmdTable

void PortSampleRateSet(struct SoundInfo *soundInfo);"""),

        # --- the sample rate ------------------------------------------------
        # Two problems in one function.  The device rate is the browser's to
        # choose, not one of the GBA's twelve; and both VCOUNT spins would hang
        # forever, because VCOUNT is plain memory in this port and nothing
        # advances it from inside this call.  That second one is not a
        # cosmetic difference -- it is a boot hang.
        ("""    soundInfo->pcmSamplesPerVBlank = gPcmSamplesPerVBlankTable[freq - 1];
    soundInfo->pcmDmaPeriod = PCM_DMA_BUF_SIZE / soundInfo->pcmSamplesPerVBlank;
    // LCD refresh rate 59.7275Hz
    soundInfo->pcmFreq = (597275 * soundInfo->pcmSamplesPerVBlank + 5000) / 10000;
    // CPU frequency 16.78Mhz
    soundInfo->divFreq = (0x1000000 / soundInfo->pcmFreq + 1) >> 1;
    // Turn off timer 0.
    REG_TM0CNT_H = 0;
    // cycles per LCD fresh 280896
    REG_TM0CNT_L = -(280896 / soundInfo->pcmSamplesPerVBlank);
    m4aSoundVSyncOn();
    while (*(vu8 *)REG_ADDR_VCOUNT == 159)
        ;
    while (*(vu8 *)REG_ADDR_VCOUNT != 159)
        ;
    REG_TM0CNT_H = TIMER_ENABLE | TIMER_1CLK;""",
         """    /* PORT: the AudioContext picks the rate and the mixer renders natively
     * at it, so none of the twelve fixed rates or Timer 0 applies.  The two
     * VCOUNT spins that followed are gone because they cannot terminate --
     * VCOUNT is ordinary memory here and only the frame loop advances it, and
     * this runs inside m4aSoundInit long before the first frame. */
    PortSampleRateSet(soundInfo);
    m4aSoundVSyncOn();"""),

        # --- three function pointers stored at the wrong type ----------------
        ("""    soundInfo->CgbOscOff = (void (*)(u8))nullsub_141;
    soundInfo->MidiKeyToCgbFreq = (u32 (*)(u8, u8, u8))nullsub_141;""",
         """    /* PORT: nullsub_141 is void(void).  Storing it as void(u8) and
     * u32(u8,u8,u8) is free on ARM -- the arguments sit unread in r0-r2 --
     * and traps in wasm, which checks the callee's type at every indirect
     * call.  MPlayExtender overwrites both a moment later and SoundClear
     * guards on cgbChans being non-null, so neither is reachable today; a
     * wasm trap is unrecoverable and this is one line. */
    soundInfo->CgbOscOff = PortNullCgbOscOff;
    soundInfo->MidiKeyToCgbFreq = PortNullMidiKeyToCgbFreq;"""),

        # --- a BIOS call nothing makes --------------------------------------
        # The MusicPlayerJumpTableCopy entry that used to be here is gone.  It
        # could never fire -- rewrite_asm_statements runs first and had already
        # replaced its `asm("swi 0x2A")` with a comment, so the pattern never
        # matched and every sync reported the sound driver as changed upstream.
        # The translation lives in rewrite_asm_statements now, next to swi 3.
    ],

    'm4a.h': [
        ("extern u8 gMPlayMemAccArea[0x10];",
         "/* PORT: fixed address, see platform/port/prelude.h */"),
        ("extern MPlayFunc gMPlayJumpTable[36];\n"
         "extern struct MusicPlayerInfo gMPlayInfo_0;\n"
         "extern struct MusicPlayerInfo gMPlayInfo_1;\n"
         "extern struct MusicPlayerInfo gMPlayInfo_2;\n"
         "extern struct MusicPlayerInfo gMPlayInfo_3;",
         "/* PORT: fixed addresses, see platform/port/prelude.h */"),
        ("extern struct CgbChannel gCgbChans[4];",
         "/* PORT: fixed address, see platform/port/prelude.h */"),
        ("extern char gNumMusicPlayers[];\nextern char gMaxLines[];",
         "/* PORT: linker.ld sets these to the literal values 4 and 0, and the\n"
         " * two macros below cast the address to an integer.  prelude.h. */"),

        # MPlayMain is reached only as soundInfo->func, always with the player
        # in r0; the chain of four players in MPlayOpen depends on it.
        ("void MPlayMain(void);",
         "void MPlayMain(struct MusicPlayerInfo *);  /* PORT: takes the player */"),
        # SoundMainBTM is gMPlayJumpTable[35], which Clear64byte calls as
        # void(*)(void *).
        ("void SoundMainBTM(void);",
         "void SoundMainBTM(void *);  /* PORT: it is Clear64byte's worker */"),
        # ply_note is soundInfo->plynote, called as (cmd - 0xCF, player, track).
        ("void ply_note(struct MusicPlayerInfo *, struct MusicPlayerTrack *);",
         "void ply_note(u32, struct MusicPlayerInfo *, struct MusicPlayerTrack *);"),

        ("void CgbOscOff(u8);",
         "void CgbOscOff(u8);\nvoid PortNullCgbOscOff(u8);\n"
         "u32 PortNullMidiKeyToCgbFreq(u8, u8, u8);"),
    ],
}


SRAM_RELOC = {
    'save.c': [
        ('(u8 *)0xE000000', '(u8 *)0x09000000'),
    ],
    'agb_sram.h': [
        ('#define SRAM 0x0E000000', '#define SRAM 0x09000000'),
        ('#define SRAM_ADR                0x0e000000',
         '#define SRAM_ADR                0x09000000'),
    ],
}


# INCBIN in the GBA build is expanded by the decomp's own `preproc` tool, which
# reads the referenced binary and pastes it in as an initialiser.  The port has
# no preproc in its pipeline, so it does the same expansion here.  The assets
# are read out of the decomp checkout at build time and land in build/ -- the
# port itself ships no game data.
RE_INCBIN = re.compile(r'INCBIN_([US](?:8|16|32))\(\s*"([^"]+)"\s*\)')



def load_stub_returns(path):
    """{symbol: literal} from tools/stub_returns.conf.

    A stub that returns 0 can wedge the game when the caller reads 0 as a
    state ("not finished yet").  This file records the cases where the port
    knows a different answer is correct."""
    out = {}
    if path and Path(path).exists():
        for line in Path(path).read_text().splitlines():
            line = line.split('#')[0].strip()
            if line:
                parts = line.split()
                if len(parts) == 2:
                    out[parts[0]] = parts[1]
    return out


class Report:
    def __init__(self):
        self.counts = {}
        self.stubs = []
        self.unhandled = []
        self.missing_assets = []
        self.incbin_bytes = 0

    def bump(self, key, n=1):
        self.counts[key] = self.counts.get(key, 0) + n


def strip_register_pins(text, rep):
    def sub(m):
        rep.bump('register pins removed')
        return ''
    return RE_REG_PIN.sub(sub, text)


def rewrite_asm_statements(text, path, rep):
    """Replace inline asm with an equivalent C statement, or delete it."""

    def sub(m):
        body = m.group('body')

        # ".include" wrappers are handled separately; leave them for now.
        if '.include' in body:
            return m.group(0)

        template = body.split(':')[0].strip()
        outs = RE_OUT_CONSTRAINT.findall(body)
        ins = RE_IN_OPERAND.findall(body)

        # --- pure barriers: asm(""), asm("":::"memory"), asm("":::"r0") ------
        if template in ('""', "''"):
            if not outs:
                rep.bump('barriers removed')
                return '/* PORT: asm barrier removed */'
            # asm("" : "+r"(v))  -- v is read and written, value unchanged.
            if re.search(r'"\+r"', body):
                rep.bump('barriers removed (value preserved)')
                return ' '.join('(void)%s;' % o for o in outs)
            # asm("" : "=r"(v))  -- v takes whatever was in the register.
            # Undefined on real hardware too; make it deterministic.
            rep.bump('undefined-value barriers zeroed')
            return ' '.join('%s = 0;' % o for o in outs)

        # --- the handful of real instructions -------------------------------
        # asm("mov %0, %1" : "=r"(a) : "r"(b))
        if re.match(r'"mov\s*%0,\s*%1"', template) and len(outs) == 1 and len(ins) == 1:
            rep.bump('mov translated')
            return '%s = %s;' % (outs[0], ins[0])

        # asm("mov\t%0, #0" : "=r"(a))
        if re.match(r'"mov\\?t?\s*%0,\s*#0"', template) and len(outs) == 1:
            rep.bump('mov #0 translated')
            return '%s = 0;' % outs[0]

        # asm("ldr %0, [%1, #8]" : "=r"(a) : "r"(b))
        # asm("swi\t3") -- BIOS Halt.  The port has no interrupts to wait for;
        # the platform layer decides what halting means.
        if re.match(r'"swi\\?t?\s*3"', template):
            rep.bump('swi 3 (Halt) translated')
            return 'PortHalt();'

        # asm("swi 0x2A") -- BIOS MusicPlayerOpen, the whole body of
        # MusicPlayerJumpTableCopy.  Nothing in the game calls it: SoundInit
        # uses the sound library's own MPlayJumpTableCopy instead, and the
        # port fills gMPlayJumpTable from platform/m4a_mixer.c.  So the
        # function is dead code and an empty body is the correct translation.
        #
        # This used to be handled by an M4A_PATCHES entry that replaced the
        # whole function, and that entry could never fire: this rewriter runs
        # first and had already replaced the asm with an UNHANDLED comment, so
        # the pattern it was written against no longer existed.  The result was
        # two report lines a sync -- one saying the asm was unhandled and one
        # blaming an upstream change to the sound driver that had not happened.
        # Both were false, but "the sound driver has changed upstream" is
        # exactly the kind of thing that has to stay believable, so it is fixed
        # here rather than at the far end.
        if re.match(r'"swi\\?t?\s*0x2A"', template, re.IGNORECASE):
            rep.bump('swi 0x2A (MusicPlayerOpen) dropped -- never called')
            return '/* PORT: BIOS MusicPlayerOpen (swi 0x2A), never called */'

        mldr = re.match(r'"ldr\s*%0,\s*\[%1,\s*#(\d+)\]"', template)
        if mldr and len(outs) == 1 and len(ins) == 1:
            rep.bump('ldr translated')
            return '%s = *(u32 *)((u8 *)(%s) + %s);' % (outs[0], ins[0], mldr.group(1))

        rep.unhandled.append('%s: %s' % (path.name, body.strip()[:90]))
        return '/* PORT: UNHANDLED ASM: %s */' % body.strip()[:90].replace('*/', '* /')

    return RE_ASM_STMT.sub(sub, text)


def stub_naked_wrappers(text, rep, returns=None):
    """A NAKED function whose body is `.include`d reference assembly has no C at
    all.  Replace it with a stub that reports itself the first time it runs."""

    def sub(m):
        ret = ' '.join(m.group('ret').split())
        name = m.group('name')
        args = m.group('args').strip() or 'void'
        rep.stubs.append(name)
        rep.bump('asm wrappers stubbed')
        body = 'PortMissingFunction("%s");' % name
        if ret != 'void':
            body += ' return (%s)%s;' % (ret, (returns or {}).get(name, '0'))
        return '%s %s(%s) { %s }' % (ret, name, args, body)

    return RE_NAKED_WRAPPER.sub(sub, text)


def expand_incbin(text, decomp, rep):
    """Paste referenced binaries in as C initialisers, the way preproc does."""

    def sub(m):
        kind, rel = m.group(1), m.group(2)
        path = decomp / rel
        if not path.exists():
            rep.missing_assets.append(rel)
            return '{ 0 }'

        data = path.read_bytes()
        width = int(kind[1:]) // 8
        signed = kind[0] == 'S'
        if len(data) % width:
            data += b'\0' * (width - len(data) % width)

        values = []
        for i in range(0, len(data), width):
            v = int.from_bytes(data[i:i + width], 'little', signed=signed)
            values.append(hex(v) if v >= 0 else str(v))

        rep.bump('INCBIN files expanded')
        rep.incbin_bytes += len(data)
        return '{ ' + ', '.join(values) + ' }'

    return RE_INCBIN.sub(sub, text)


def drop_static_on_exported(text, exported, rep):
    """Remove `static` where a header also declares the symbol `extern`.

    agbcc (gcc 2.95) accepted a static definition of a symbol that a header had
    already declared extern; clang rejects it outright.  The header is the
    authority here -- other files reference these -- so the definition loses
    its `static`."""

    def sub(m):
        if m.group('name') in exported:
            rep.bump('redundant `static` dropped')
            return m.group(0).replace('static', '/* PORT: static */', 1)
        return m.group(0)

    return re.sub(r'^static\s+(?:const\s+)?[\w\s\*]*?\b(?P<name>\w+)\s*\[',
                  sub, text, flags=re.M)


def apply_m4a_patches(text, name, rep):
    """The sound driver's four source patches and its header's three wrong
    prototypes.  A pattern that stops matching is reported rather than skipped:
    silently not applying the SampleFreqSet patch gives a boot that hangs in a
    VCOUNT spin, which is a long way from the symptom back to this file."""
    for old, new in M4A_PATCHES.get(name, ()):
        if old in text:
            text = text.replace(old, new, 1)
            rep.bump('m4a sites patched')
        else:
            rep.unhandled.append(
                '%s: an M4A_PATCHES pattern no longer matches -- the sound '
                'driver has changed upstream: %s'
                % (name, ' '.join(old.split())[:70]))
    return text


def rewrite_source(text, path, rep, decomp=None, exported=None, returns=None):
    text = strip_register_pins(text, rep)
    text = stub_naked_wrappers(text, rep, returns)
    text = rewrite_asm_statements(text, path, rep)
    if decomp is not None:
        text = expand_incbin(text, decomp, rep)
    if exported:
        text = drop_static_on_exported(text, exported, rep)
    # NAKED itself is left alone: it is a macro, and the defines.h override
    # expands it to nothing.  Rewriting the text would corrupt the `#define
    # NAKED ...` line in the header that declares it.
    return text


# ---------------------------------------------------------------------------
# header overrides
# ---------------------------------------------------------------------------

MACRO_OVERRIDE = '''\
#ifndef GUARD_PORT_GBA_MACRO_H
#define GUARD_PORT_GBA_MACRO_H

/* Generated by tools/portify.py -- do not edit.
 *
 * The original header is preserved as macro_agb.h.  Everything in it is fine
 * on a host except the DMA macros, which work by writing the DMA control
 * register and relying on the hardware to notice.  There is no hardware here,
 * so those three macros are redirected into the platform layer.  Every other
 * Dma* macro in the decomp is built on top of DmaSet, so this catches them
 * all. */

#include "gba/macro_agb.h"
#include "port/dma.h"

#undef DmaSet
#define DmaSet(dmaNum, src, dest, control) \\
    PortDmaSet((dmaNum), (const void *)(src), (void *)(dest), (u32)(control))

#undef DmaStop
#define DmaStop(dmaNum) PortDmaStop(dmaNum)

/* Our DMA is synchronous, so there is never anything to wait for. */
#undef DmaWait
#define DmaWait(dmaNum) ((void)0)

#endif /* GUARD_PORT_GBA_MACRO_H */
'''

DEFINES_OVERRIDE = '''\
#ifndef GUARD_PORT_GBA_DEFINES
#define GUARD_PORT_GBA_DEFINES

/* Generated by tools/portify.py -- do not edit.
 *
 * The original header is preserved as defines_agb.h.  The GBA memory-map
 * constants in it (VRAM, PLTT, OAM, EWRAM_START ...) are kept exactly as they
 * are: the port reserves those addresses inside the wasm linear memory, so
 * `(void *)VRAM` is a genuinely valid pointer.  See docs/ARCHITECTURE.md.
 *
 * Only the two section attributes have to go -- `ewram_data` / `iwram_data`
 * are ARM linker-script sections with no meaning for wasm-ld. */

#include "gba/defines_agb.h"

#undef IWRAM_DATA
#define IWRAM_DATA
#undef EWRAM_DATA
#define EWRAM_DATA
#undef NAKED
#define NAKED

/* The BIOS interrupt vector is the last *word* of IWRAM -- four bytes at
 * 0x3007FFC, with the region ending at 0x3008000.  defines_agb.h spells it
 * `(*(void **)0x3007FFC)`, which on a 64-bit host is an eight-byte store
 * running four bytes past the end of the mapping, and the write segfaults.
 *
 * PTR32 keeps it four bytes there and is a plain `void *` everywhere else, so
 * the ILP32 builds see exactly what they saw before.  This is the same problem
 * as a structure's pointer member and not the same fix, because there is no
 * structure -- it is a naked address, which is why the layout assertions have
 * nothing to say about it.  docs/SIXTYFOUR.md's warning about the ~190
 * linker-placed symbols whose extents nothing asserts is precisely this. */
#undef INTR_VECTOR
#define INTR_VECTOR (*(PTR32(void) *)0x3007FFC)

#endif /* GUARD_PORT_GBA_DEFINES */
'''


def write_overrides(out_include, rep):
    gba = out_include / 'gba'
    (gba / 'macro.h').rename(gba / 'macro_agb.h')
    (gba / 'macro.h').write_text(MACRO_OVERRIDE)
    (gba / 'defines.h').rename(gba / 'defines_agb.h')
    (gba / 'defines.h').write_text(DEFINES_OVERRIDE)
    rep.bump('headers overridden', 2)


# ---------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--decomp', required=True, type=Path,
                    help='path to the katam decompilation checkout')
    ap.add_argument('--out', required=True, type=Path,
                    help='directory to write the portable source tree into')
    args = ap.parse_args()

    decomp, out = args.decomp, args.out
    if not (decomp / 'include' / 'gba' / 'macro.h').exists():
        sys.exit('error: %s does not look like a katam checkout' % decomp)

    if out.exists():
        shutil.rmtree(out)
    (out / 'src').mkdir(parents=True)
    shutil.copytree(decomp / 'include', out / 'include')

    rep = Report()
    returns = load_stub_returns(Path(__file__).parent / 'stub_returns.conf')

    # The C++ compatibility pass over the headers has to run before anything
    # reads them, because the two things the source pass needs -- the real
    # prototype of every function, and which structures end in a `[0]` array --
    # are read back out of these files.  See tools/cxxify.py for why the port
    # compiles the game as C++ at all; the short version is that a 64-bit build
    # needs 4-byte pointer members and C has no way to spell one.
    #
    # Every transform is valid C as well, so this runs for all four builds
    # rather than only the 64-bit ones.  That is deliberate: it means the ILP32
    # builds are the test of it, and their frame output must not move.
    # Collected before the loop, from the headers as the decompilation wrote
    # them: which typedefs resolve to a pointer is a property of the tree, and
    # reading it back after the rewriting has begun would see a half-rewritten
    # one.
    narrow_typedefs = narrow32.pointer_typedefs(out / 'include')

    for hp in sorted((out / 'include').rglob('*.h')):
        text = hp.read_text(errors='replace')
        # cxxify first, narrow32 second, and the order is load-bearing.
        # cxxify generates a converting constructor per member type for each
        # transparent union; if narrowing has already happened those
        # constructors take a PTR32 instead of the pointer the call sites
        # actually pass, and every such call stops compiling.  Narrowing after
        # leaves the constructor signatures alone and rewrites only the member
        # declarations, which is what both halves want.
        new = cxxify.rewrite_header(text, rep, hp.name)
        new = narrow32.narrow_members(new, rep, name=hp.name,
                                      typedefs=narrow_typedefs)
        if new != text:
            hp.write_text(new)
    cxx_protos = cxxify.header_function_prototypes(out / 'include')
    cxx_flex = cxxify.flex_array_types(out / 'include')

    # Every symbol the headers declare `extern`.  A .c file that defines one of
    # these as `static` is the agbcc-ism handled in drop_static_on_exported.
    exported = set()
    for hp in (out / 'include').rglob('*.h'):
        for m in re.finditer(r'\bextern\b[^;\n]*?\b(\w+)\s*(?:\[|;)',
                             hp.read_text(errors='replace')):
            exported.add(m.group(1))

    # src/ holds finished files; wip/ holds files still being decompiled.  The
    # GBA build keeps wip/ out of the link because a partially-decompiled file
    # collides with its .s counterpart.  The port has no .s counterparts, so it
    # wants both.
    # A file can exist in both trees while it is being decompiled, and neither
    # copy is a superset of the other: src/flamer.c defines 4 functions and
    # wip/flamer.c defines 38 *different* ones, because the GBA build takes the
    # rest from asm/flamer.s.  The port has no assembly at all, so it needs
    # every body it can get -- the two copies are concatenated into one file.
    # They are complementary by construction: the same function cannot be in
    # both, or the GBA build itself would not link.
    #
    # Picking one and dropping the other is what produced the port's nastiest
    # bug so far: dropping wip/flamer.c left `nullsub_125` declared, placed in
    # a dispatch table, and never defined.  wasm-ld resolves an address-taken
    # undefined function to a null table entry rather than failing the link, so
    # nothing complained until the game dispatched through it and died.
    #
    # If the two copies ever do overlap, this is a duplicate-symbol link error
    # -- loud, and far easier to diagnose than the silent version above.
    written = {}
    for tree in ('src', 'wip'):
        srcdir = decomp / tree
        if not srcdir.exists():
            continue
        for path in sorted(srcdir.rglob('*.c')):
            if path.name in REPLACED_FILES:
                rep.bump('files replaced by platform layer')
                continue
            dst = written.get(path.name, out / 'src' / path.relative_to(srcdir))
            dst.parent.mkdir(parents=True, exist_ok=True)
            text = rewrite_source(path.read_text(errors='replace'), path, rep,
                                  decomp=decomp, exported=exported,
                                  returns=returns)
            if path.name == 'task.c' and TASK_DTOR_CALL in text:
                text = text.replace(TASK_DTOR_CALL, TASK_DTOR_CHECKED, 1)
                text = 'void PortCallDtor(struct Task *);\n' + text
                rep.bump('TaskDestroy dtor call made checkable')
            for old, new in SRAM_RELOC.get(path.name, ()):
                if old in text:
                    text = text.replace(old, new)
                    rep.bump('save-memory address relocated')
            text = apply_m4a_patches(text, path.name, rep)
            casts = FNPTR_CASTS.get(path.name, ())
            if casts:
                hit = False
                for old, new in casts:
                    if old in text:
                        text = text.replace(old, new)
                        rep.bump('mis-cast function pointers adapted')
                        hit = True
                if hit:
                    text = FNPTR_ADAPTER_DECLS[path.name] + text
            for old, new in RAW_DMA.get(path.name, ()):
                if old in text:
                    text = text.replace(old, new)
                    rep.bump('raw DMA register writes routed through PortDmaSet')
                else:
                    rep.unhandled.append(
                        '%s: RAW_DMA pattern no longer matches -- the tilemap '
                        'blitter has changed upstream' % path.name)
            for old, new in CODE_IN_RAM.get(path.name, ()):
                if old in text:
                    text = text.replace(old, new)
                    rep.bump('calls through copied machine code redirected')
                else:
                    rep.unhandled.append(
                        '%s: a CODE_IN_RAM pattern no longer matches -- a call '
                        'through a RAM copy of a function is left in place and '
                        'will trap: %s' % (path.name, ' '.join(old.split())[:70]))
            for old, new in NULL_DEREFS.get(path.name, ()):
                if old in text:
                    text = text.replace(old, new, 1)
                    rep.bump('null dereferences guarded')
                else:
                    rep.unhandled.append(
                        '%s: a NULL_DEREFS pattern no longer matches -- if the '
                        'decompilation has guarded it upstream, drop the entry; '
                        'if not, the native build will segfault' % path.name)
            for old, new, *count in SESSION_EDITS.get(path.name, ()):
                if text.count(old) != (count or [1])[0]:
                    sys.exit('portify: %s: a SESSION_EDITS pattern matches %d '
                             'times: %s' % (path.name, text.count(old), old[:90]))
                text = text.replace(old, new)
                rep.bump('edits for network sessions')
            # Every console saves, not only the first player's.  One place also
            # moves the story on where it saves, which would split the session.
            for old, new in (('gLocalPlayerId == gUnk_0203AD24', 'TRUE /* PORT: all save */'),
                             ('gLocalPlayerId != gUnk_0203AD24', 'FALSE /* PORT: all save */')):
                if old in text:
                    text = text.replace(old, new)
                    rep.bump('files in which every console saves')
            wild = WILD_READS.get(path.name)
            if wild:
                reads, decl = wild
                hit = False
                for old, new in reads:
                    if old in text:
                        text = text.replace(old, new)
                        rep.bump('reads through not-yet-valid pointers guarded')
                        hit = True
                    else:
                        rep.unhandled.append('%s: a WILD_READS pattern no longer '
                                             'matches: %s' % (path.name, old[:70]))
                if hit:
                    text = decl + text
            for old, new in DECL_FIXES.get(path.name, ()):
                if old in text:
                    text = text.replace(old, new)
                    rep.bump('conflicting prototypes corrected')
            if path.name in UNDEF_NONMATCHING:
                text = ('/* PORT: %s */\n#undef NONMATCHING\n\n'
                        % UNDEF_NONMATCHING[path.name]) + text
                rep.bump('files built from the matching branch instead')
            # Last, and before the src/wip merge rather than after it: the
            # merge concatenates this file with one that has already been
            # through here, and cxxify's site table reports a pattern that no
            # longer matches -- which a second pass over the same text would
            # trip on every time.  Each half is rewritten exactly once.
            text = cxxify.rewrite_source(text, rep, path.name, cxx_protos, cxx_flex)
            # Structures defined in a .c file rather than a header need
            # narrowing every bit as much as the ones in include/, and for a
            # while they did not get it.
            #
            # Nothing about a structure's *location* decides whether its
            # pointer members have to be four bytes.  What decides it is
            # whether anything outside this compiler cares about the layout --
            # and the game's own allocator does, for every one of these:
            #
            #     TaskCreate(ObjectMain, sizeof(struct CutsceneTrigger), ...)
            #
            # A struct that is 48 bytes bigger does not corrupt anything by
            # itself.  It makes the allocation bigger, so the fixed 0x2604-byte
            # IWRAM heap fills sooner, so some later object misses IWRAM and
            # falls back to EWRAM -- which TaskCreate does silently and by
            # design.  The two builds are still computing the same thing; they
            # have stopped keeping it in the same place, and the frame that
            # finally looks different is hundreds of frames downstream.
            #
            # 24 structures and one union were this, all defined in .c files:
            # CutsceneTrigger, AreaMap, WorldMap, Unk_080880AC and the rest.
            # tools/abi_size_diff.py is what found them and is what keeps them
            # found -- it compares every DWARF type size between the ILP32 and
            # LP64 builds, which is the check `make layout-check` cannot make
            # because a type only enters gba_layout.h if it has a known console
            # address to be checked against.
            #
            # Same ordering rule as the headers: cxxify first, narrow second.
            text = narrow32.narrow_members(text, rep, name=path.name,
                                           typedefs=narrow_typedefs)
            # A file-scope array of pointers that something casts to a
            # four-byte-strided type.  Not a structure member, so
            # narrow_members above never sees it -- see ALIASED_ARRAYS.
            text = narrow32.apply_aliased_arrays(text, path.name, rep)
            if path.name in written:
                text = ('%s\n\n/* ---- PORT: merged from %s/%s ---- */\n\n%s'
                        % (dst.read_text(), tree, path.name, text))
                rep.bump('src/wip twins merged into one file')
            else:
                written[path.name] = dst
                rep.bump('C files copied')
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_text(text)
        # .inc.c fragments and any per-file headers next to the sources
        for path in sorted(list(srcdir.rglob('*.h')) + list(srcdir.rglob('*.inc.c'))):
            rel = path.relative_to(srcdir)
            dst = out / 'src' / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_text(rewrite_source(path.read_text(errors='replace'), path, rep))

    for path in sorted((out / 'include').rglob('*.h')):
        text = path.read_text(errors='replace')
        new = rewrite_source(text, path, rep)
        for old, repl in SRAM_RELOC.get(path.name, ()):
            if old in new:
                new = new.replace(old, repl)
                rep.bump('save-memory address relocated')
        new = apply_m4a_patches(new, path.name, rep)
        if path.name == 'task.h' and TASK_PTR_ORIGINAL in new:
            new = new.replace(TASK_PTR_ORIGINAL, TASK_PTR_CHECKED)
            rep.bump('TaskGetStructPtr made checkable')
        if new != text:
            path.write_text(new)

    # Where these match nothing the loops above say nothing or only add a line to the report. Without them the sources still
    # compile, but consoles in a session save and move the story on differently, or the save memory is outside the map.
    for what, count in (('files in which every console saves', 10), ('save-memory address relocated', 3),
                        ('m4a sites patched', 11), ('null dereferences guarded', 1)):
        if rep.counts.get(what) != count:
            sys.exit('portify: "%s": %s, not %d. Has the decompilation changed there?' % (what, rep.counts.get(what), count))

    draw_order.apply(out, rep)
    gba_reads.apply(out, rep)
    rom_tables.apply(out, decomp / 'katam.elf', rep)
    write_overrides(out / 'include', rep)

    (out / 'PORTIFY_REPORT.txt').write_text(format_report(rep))
    print(format_report(rep))


def format_report(rep):
    lines = ['portify.py report', '=' * 40]
    for k in sorted(rep.counts):
        lines.append('%-40s %d' % (k, rep.counts[k]))
    lines.append('%-40s %d KiB' % ('game assets pasted in via INCBIN',
                                   rep.incbin_bytes // 1024))
    if rep.missing_assets:
        lines.append('%-40s %d  <-- these will render as zeros'
                     % ('INCBIN files NOT FOUND', len(rep.missing_assets)))
    lines.append('')
    lines.append('functions stubbed (no C body exists): %d' % len(rep.stubs))
    for name in sorted(rep.stubs):
        lines.append('    %s' % name)
    if rep.unhandled:
        lines.append('')
        lines.append('UNHANDLED inline asm (%d) -- these need hand translation:' % len(rep.unhandled))
        for u in rep.unhandled:
            lines.append('    %s' % u)
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    main()
