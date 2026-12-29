"""
gba_reads.py -- accesses the game makes outside its memory.

A GBA answers them; a 3DS stops the program, and a wasm build returns whatever is there.

Reading address 0 and up from outside the BIOS gives the last opcode the BIOS fetched:
0xE3A02004 after a software interrupt and 0xE55EC002 after a hardware interrupt.  One of
the two is always the last during play, so a branch on such a value has a known result if
both give the same one.  That holds for every NULL read below.  Writes there do nothing.
PORT_OR_BIOS(p) reads the first of the two in place of NULL, where the value goes on into the state.

gCurLevelInfo[0xFF] ("no player is in this room") reads 0x02089B08 and up, a mirror of
0x02009B08.  That part of the heap is not reached in play and reads as zero.  Index 60 is
in unused EWRAM and always zero.  Full snapshots contain it.  Lean ones (port/core/katam_lean.c)
leave it out until the game has got `ewram_end` in place of memory, and may have written there.

Work RAM repeats every 0x40000 bytes up to 0x02FFFFFF.  The collision map is read there when
a place lies above the room, because y is unsigned: PORT_EWRAM() gives the byte that the
address stands for.

More things that end differently here than there: shifting by 32 or more (PortLsl() and so on), dividing by zero, which gives 0 on
the cartridge, and a search without an end.
"""

import re
import sys

NO_LEVEL = 60  # 0x02023530 + 60 * 0x668 = 0x0203B590

# file: [(old, new, how often it occurs, None = at least once)]
EDITS = [
    ('pause_area_map.c', [
        # Rooms in an odd column: STRH goes to the even address below, and LDR turns the word so
        # that its top byte is the one at address - 1.
        ("        u16 curEntry16 = *(u16*)tileAddress;\n        u32 curEntry32 = *(u32*)tileAddress;\n",
         "        u16 curEntry16;\n", 1),
        ("            *(u16*)tileAddress = newEntry;", "            *(u16*)(tileAddress & ~1) = newEntry;", 1),
        ("                *(u16*)tileAddress = tilemapEntries[0] << 0x8 | curEntry32 >> 0x18;\n"
         "                tileAddress += 2;\n"
         "                *(u16*)tileAddress = tilemapEntries[2] << 0x8 | tilemapEntries[1];\n"
         "                tileAddress += 2;\n"
         "                *(u16*)tileAddress = *(u8*)tileAddress << 0x8 | tilemapEntries[3];",
         "                *(u16*)(tileAddress - 1) = tilemapEntries[0] << 0x8 | *(u8*)(tileAddress - 1);\n"
         "                tileAddress += 2;\n"
         "                *(u16*)(tileAddress - 1) = tilemapEntries[2] << 0x8 | tilemapEntries[1];\n"
         "                tileAddress += 2;\n"
         "                *(u16*)(tileAddress - 1) = *(u8*)tileAddress << 0x8 | tilemapEntries[3];", 1),
    ]),
    ('mega_titan.c', [
        # An arm's first state runs before its parent is set.  Not zero in either case.
        ("if (((struct MegaTitan *)arm->base.parent)->unkC4)",
         "if (!arm->base.parent || ((struct MegaTitan *)arm->base.parent)->unkC4)", 8),
    ]),
    # The link cable's interrupt routine is copied to RAM as data, and nothing calls it.
    ('multi_sio.c', [
        ("    CpuCopy32(MultiSioRecvBufChange, gMultiSioRecvFuncBuf, sizeof(gMultiSioRecvFuncBuf));\n"
         "    CpuCopy32(MultiSioIntr,          gMultiSioIntrFuncBuf, sizeof(gMultiSioIntrFuncBuf));\n", "", 1),
    ]),
    ('sio32_multi_load.c', [
        ("    CpuCopy32(Sio32MultiLoadIntr, gMultiSioIntrFuncBuf, sizeof(gMultiSioIntrFuncBuf));\n", "", 1),
    ]),
    ('dark_mind.c', [
        # The laser is gone and a mirror still waits for it.  Both opcodes are places far to the left of
        # every room: no overlap.
        ("    if (ObjectHitboxesOverlap(&r4->unk0.base, &r2->laser->base))",
         "    if (r2->laser && ObjectHitboxesOverlap(&r4->unk0.base, &r2->laser->base))", 1),
        # The shower of its laser is gone: neither opcode is a player or a room, so nothing stops.
        ("static void sub_0811473C(struct Object *r4)\n{\n",
         "static void sub_0811473C(struct Object *r4)\n{\n    if (!r4)\n        return;\n", 1),
        # An eye without its owner.  The two opcodes give two pictures, so the original has no fixed
        # result; it keeps the one it has.
        ("        switch (r5->unk8)\n        {\n        default:\n            r5->sprite.variant = r6->unkBE + 2;",
         "        if (r6) switch (r5->unk8)\n        {\n        default:\n            r5->sprite.variant = r6->unkBE + 2;", 1),
        # Hit hard enough while it enters, it attacks before its two companions exist.  Reading
        # them never gives the 0x2000 that ends this state, and a write to the BIOS does nothing.
        ("        r6->unkB4->unkA0 += 0x100;\n", "        if (r6->unkB4 != NULL) {\n        r6->unkB4->unkA0 += 0x100;\n", 2),
        ("        r6->unkB8->unkA2 = r6->unkB4->unkA2;\n", "        r6->unkB8->unkA2 = r6->unkB4->unkA2;\n        }\n", 2),
        ("        sub_08109DC4(r5->unkB4, &v1, &v2);\n", "        if (r5->unkB4 == NULL)\n            return;\n        sub_08109DC4(r5->unkB4, &v1, &v2);\n", 2),
    ]),
    ('dark_meta_knight.c', [
        # A tornado that outlives him.  Bit 0x1000 is clear in both opcodes.
        ("    if (objBase->roomId != 0xFFFF && dmk->obj.base.flags & 0x1000)\n        objBase->roomId = 0xFFFF;\n    if (objBase->parent &&",
         "    if (objBase->roomId != 0xFFFF && dmk && dmk->obj.base.flags & 0x1000)\n        objBase->roomId = 0xFFFF;\n    if (objBase->parent &&", None),
        # Hit by something that belongs to nobody.  Byte 0 is 4 or 2, so it is no Kirby.
        ("            if (!((struct Kirby *)objBase->parent)->base.header.kind)\n",
         "            if (objBase->parent && !((struct Kirby *)objBase->parent)->base.header.kind)\n", 1),
    ]),
    ('boxy.c', [
        # Bit 0x1000 is clear in both.
        ("        if (boxy->unkB4->base.flags & 0x1000)", "        if (boxy->unkB4 && boxy->unkB4->base.flags & 0x1000)", 1),
    ]),
    ('crazy_hand.c', [
        # Bit 0x200 is clear in both.
        ("        if (!(ch->unkB4->obj.base.flags & 0x200))", "        if (!ch->unkB4 || !(ch->unkB4->obj.base.flags & 0x200))", 1),
    ]),
    ('blockin.c', [
        # What hit it may be gone and its memory in use by something else, so that this is no
        # address.  Only the side it looks to while it wakes up depends on it.
        ("arg0->kirby3->base.parent != NULL)", "PORT_IN_MEMORY(arg0->kirby3->base.parent))", 1),
    ]),
    ('moley.c', [
        # Not used if there is no parent.
        ("    struct Kirby *kirby = moley->obj.kirby3;\n\n    ObjectSetFunc(obj, 0, sub_080ECDE0);",
         "    struct Kirby *kirby = moley ? moley->obj.kirby3 : NULL;\n\n    ObjectSetFunc(obj, 0, sub_080ECDE0);", 1),
    ]),
    ('scroll_lock.c', [
        # Everybody is here, but not all are inside: i was never set.  The original has a register
        # there that nothing has written since the start, so 0.
        ("    struct Unk_0811C9D4_0 *p = scrollLock->unk8C;\n    s8 i;\n    u16 roomId",
         "    struct Unk_0811C9D4_0 *p = scrollLock->unk8C;\n    s8 i = 0;\n    u16 roomId", 1),
        ("    struct Unk_0811C9D4 *p = scrollLock->unk8C;\n    u8 i;\n    u16 roomId = ",
         "    struct Unk_0811C9D4 *p = scrollLock->unk8C;\n    u8 i = 0;\n    u16 roomId = ", 1),
    ]),
    ('sprite.c', [
        ("    u32 pair;", "    u32 pair = 0;", 1),
    ]),
    ('object.h', [
        # No player is 255.
        ("((1 << (objBase)->unk56) | 0x10)", "(PortLsl(1, (objBase)->unk56) | 0x10)", 1),
    ]),
    ('mirra.c', [
        ("1 << (obj->objTemplate->unk14 - 1)", "PortLsl(1, obj->objTemplate->unk14 - 1)", 1),
        ("1 << (arg0->objTemplate->unk14 - 1)", "PortLsl(1, arg0->objTemplate->unk14 - 1)", 1),
    ]),
    ('shadow_kirby.c', [
        ("1 << (sk->objTemplate->unk16 - 1)", "PortLsl(1, sk->objTemplate->unk16 - 1)", 2),
    ]),
    ('noddy.c', [
        ("r4->base.xspeed <<= r4->subtype;", "r4->base.xspeed = PortLsl(r4->base.xspeed, r4->subtype);", 1),
        ("120 << r4->subtype", "(int)PortLsl(120, r4->subtype)", 1),
    ]),
    ('object_collision.c', [
        ("(3 << (attack->unk56 * 2))", "PortLsl(3, attack->unk56 * 2)", 2),
        ("2 << (attack->unk56 * 2)", "PortLsl(2, attack->unk56 * 2)", 1),
        ("1 << (attack->unk56 * 2)", "PortLsl(1, attack->unk56 * 2)", 1),
    ]),
    ('code_080023A4.c', [
        # Read before the first use in the original; the source only sets it on some ways.
        ("    s32 var0, var1, var2;\n    u32 ugh;\n", "    s32 var0, var1, var2;\n    u32 ugh = arg0->base.flags;\n", 2),
        # Moving tiles of the room, still in the VBlank list for one frame after their task is gone.
        ("    if ((gMainFlags & 0x800) != 0)\n        return;\n\n    var1 = sub_08002374_2();",
         "    if ((gMainFlags & 0x800) != 0 || !gUnk_02023354)\n        return;\n\n    var1 = sub_08002374_2();", 1),
        ("    return gUnk_02024ED0[var0->unk65E][\n        var0->roomWidth / 16 * y + x\n    ];",
         "    return PORT_EWRAM(gUnk_02024ED0[var0->unk65E][\n        var0->roomWidth / 16 * y + x\n    ]);", 1),
        ("    return gUnk_02024ED0[arg0->unk65E][\n        arg0->roomWidth / 16 * y + x\n    ];",
         "    return PORT_EWRAM(gUnk_02024ED0[arg0->unk65E][\n        arg0->roomWidth / 16 * y + x\n    ]);", 1),
        ("    return gUnk_02026D60[var0->unk65E][\n        var0->roomWidth / 16 * y + x\n    ];",
         "    return PORT_EWRAM(gUnk_02026D60[var0->unk65E][\n        var0->roomWidth / 16 * y + x\n    ]);", 1),
        ("    u8 old = gUnk_02024ED0[var0->unk65E][var1];\n    gUnk_02024ED0[var0->unk65E][var1] = value;",
         "    u8 old = PORT_EWRAM(gUnk_02024ED0[var0->unk65E][var1]);\n    PORT_EWRAM(gUnk_02024ED0[var0->unk65E][var1]) = value;", 1),
    ]),
    ('special_doors.c', [
        ("    door->effectObjects[0]->flags |= 0x400;\n    door->obj.unk78 = sub_0802ADAC;",
         "    if (door->effectObjects[0])\n        door->effectObjects[0]->flags |= 0x400;\n    door->obj.unk78 = sub_0802ADAC;", 1),
        # A write to the BIOS does nothing.
        ("            door->effectObject->flags |= 0x1000;\n            door->effectObject = NULL;",
         "            if (door->effectObject)\n                door->effectObject->flags |= 0x1000;\n"
         "            door->effectObject = NULL;", None),
    ]),
    ('star_stone_block.c', [
        # sub_08001678 uses it only if unk2 is 0, and then it is set.
        ("    u8 unk65E;\n", "    u8 unk65E = 0;\n", None),
    ]),
    ('object_collision.c', [
        # Bit 0x200 is clear in both opcodes.
        ("if (!(parent->flags & 0x200)) {", "if (!parent || !(parent->flags & 0x200)) {", 1),
    ]),
    ('noddy.c', [
        # Bit 0x10 is clear in both.
        ("    if (r6->base.unkC & 0x10)", "    if (r6 && r6->base.unkC & 0x10)", None),
    ]),
    ('flamer.c', [("    if (flamer->base.unkC & 0x10)", "    if (flamer && flamer->base.unkC & 0x10)", 2)]),
    ('laser_ball.c', [("    if (parent->base.unkC & 0x10)", "    if (parent && parent->base.unkC & 0x10)", None)]),
    ('ufo.c', [("    if (ufo->base.unkC & 0x10)", "    if (ufo && ufo->base.unkC & 0x10)", None)]),
    ('sir_kibble.c', [
        # Both opcodes give the same: nothing happens.
        ("    if ((parent->base.flags & 0x1000) || parent->unk80 < 1)\n        arg0->base.parent = NULL;",
         "    if (parent && ((parent->base.flags & 0x1000) || parent->unk80 < 1))\n        arg0->base.parent = NULL;", None),
    ]),
    ('kirby.c', [
        # r4 is already set in both cases, and a write to the BIOS does nothing.
        ("    if (obj->unk80 <= 0)\n        r4 = TRUE;\n    if (!(r8[kirby->idleTimer].flags & 0x400) || r4)",
         "    if (!r4 && obj->unk80 <= 0)\n        r4 = TRUE;\n    if (r4 || !(r8[kirby->idleTimer].flags & 0x400))", None),
        ("        if (r4)\n        {\n            obj->base.unkC |= 0x80;",
         "        if (r4)\n        {\n            if (obj)\n                obj->base.unkC |= 0x80;", None),
    ]),
    ('code_0800ECAC_2.c', [
        # Neither opcode is a place in a room: the target is behind, or too far up or down.
        ("        return TRUE;\n    }\n    if (a1->unk40->base.xspeed) {\n        if (a1->unk40->base.flags & 1) {\n"
         "            if (a1->unk40->base.x <= obj->base.x)",
         "        return TRUE;\n    }\n    if (obj && a1->unk40->base.xspeed) {\n        if (a1->unk40->base.flags & 1) {\n"
         "            if (a1->unk40->base.x <= obj->base.x)", None),
        # With no waypoint in reach the original looks for one forever.  In a network
        # session the CPU Kirby stays at the one where it is; single play is unchanged.
        ("        while (1) {\n            for (++r5; r5 < r4->unk18; ++r5) {\n",
         "        while (1) {\n            u16 from = r5;\n\n            for (++r5; r5 < r4->unk18; ++r5) {\n", 1),
        ("            if (r5 < r4->unk18)\n                break;\n            r5 = 0xFFFF;\n",
         "            if (r5 < r4->unk18)\n                break;\n            if (from == 0xFFFF && gPortStopSearch) {\n"
         "                gPortSearchesStopped++;\n                return a2;\n            }\n            r5 = 0xFFFF;\n", 1),
        # Neither opcode is an x near anything in a room.
        ("b = ((a1->unk40->base.x - a1->unk48->base.x) * 0x100) >> 0x10;",
         "b = a1->unk48 ? ((a1->unk40->base.x - a1->unk48->base.x) * 0x100) >> 0x10 : 0x7FFF;", None),
    ]),
    ('code_0806F780.c', [
        ("        b >>= a + 1;\n", "        b = PortLsr(b, a + 1);\n", 1),
        ("(1 << unk->unk4)", "PortLsl(1, unk->unk4)", 1),
        ("(1 << unk->unk0)", "PortLsl(1, unk->unk0)", 1),
        ("        b >>= ((a >> 0xC) + 1);\n", "        b = PortLsr(b, (a >> 0xC) + 1);\n", 1),
        # Byte 0 is 4 or 2, so it is no Kirby.
        ("    if (!kirby->base.header.kind && !(kirby->base.flags & 0x800000)\n",
         "    if (kirby && !kirby->base.header.kind && !(kirby->base.flags & 0x800000)\n", None),
        # Byte 0x82 is 0xA0 or 0x5E, so it is no ability star.
        ("                if (kirby->base.unk56 >= gNumHumanPlayers) {\n"
         "                    if (unk6C->type == OBJ_ABILITY_STAR_2)",
         "                if (unk6C && kirby->base.unk56 >= gNumHumanPlayers) {\n"
         "                    if (unk6C->type == OBJ_ABILITY_STAR_2)", None),
        ("                if (unk6C->base.header.kind != 1\n",
         "                if (!unk6C || unk6C->base.header.kind != 1\n", None),
        # The spark of a fuse that is gone goes to a place far away, and ends there.
        ("            sub_08094C50(objBase);\n        }\n", "            sub_08094C50(objBase);\n        }\n        objBase = PORT_OR_BIOS(objBase);\n", 1),
        ("    effectObject->x = objBase->x;\n    effectObject->y = objBase->y;\n    effectObject->parent = objBase;\n"
         "    effectObject->roomId = objBase->roomId;\n    r = Rand16() & 7;\n    effectObject->x += gUnk_08350EE0[r][0] * 0x100;",
         "    effectObject->x = ((struct ObjectBase *)PORT_OR_BIOS(objBase))->x;\n    effectObject->y = ((struct ObjectBase *)PORT_OR_BIOS(objBase))->y;\n    effectObject->parent = objBase;\n"
         "    effectObject->roomId = ((struct ObjectBase *)PORT_OR_BIOS(objBase))->roomId;\n    r = Rand16() & 7;\n    effectObject->x += gUnk_08350EE0[r][0] * 0x100;", 1),
        # The ability on its way to a Droppy that is gone flies to the left and down.
        ("    struct Object *obj = effectObject->parent, *obj_2;\n\n    if (effectObject->flags & 0x1000)",
         "    struct Object *obj = PORT_OR_BIOS(effectObject->parent), *obj_2;\n\n    if (effectObject->flags & 0x1000)", 1),
        # No room has either number.
        ("    effectObject->roomId = ((struct ObjectBase *)effectObject->parent)->roomId;\n",
         "    effectObject->roomId = ((struct ObjectBase *)PORT_OR_BIOS(effectObject->parent))->roomId;\n", None),
    ]),
]

RE_LEVEL = re.compile(r'\bgCurLevelInfo(?:\[((?:[^\[\]]|\[[^\]]*\])*)\]| \+ ([\w.>-]+(?:\[\w+\])?(?:\(\))?))')
SAFE = re.compile(r'\d|gLocalPlayerId$|_?i$|_?i - 1$')
# Speeds towards a target: dx * 0x100 / dist.  Dividing by this instead of 0 gives 0.
AIMING = {'batty.c', 'dark_meta_knight.c', 'dark_mind.c', 'flamer.c', 'hot_head.c', 'parasol.c', 'soarar.c', 'ufo.c'}
RE_DISTANCE = re.compile(r'/ (dist|distance|d|sqrt)\b(?=[;)])')
RE_FUNCTION = re.compile(r'^(?!static const)([A-Za-z_][^;{}=#\n]*\))\s*\n?\{\n(.*?)^\}', re.M | re.S)


def level(m):
    index = m[1] if m[1] is not None else m[2]
    if SAFE.match(index):
        return m[0]
    index = 'PortLevel(%s)' % index
    return 'gCurLevelInfo[%s]' % index if m[1] is not None else 'gCurLevelInfo + ' + index


def hud(m):
    """The HUD can be asked for something in a room that has none."""
    if 'gGameplayHudTask' not in m[2] or 'gGameplayHudTask = ' in m[2]:
        return m[0]
    result = '' if m[1].startswith(('void ', 'static void ')) else ' NULL' if '*' in m[1].split('(')[0] else ' 0'
    return m[0].replace('{\n', '{\n    if (!gGameplayHudTask)\n        return%s;\n' % result, 1)


def apply(out, rep):
    left = {}
    for name, edits in EDITS:
        left.setdefault(name, []).extend(edits)
    for p in sorted((out / 'src').rglob('*.c')) + sorted((out / 'include').rglob('*.h')):
        text = old = p.read_text()
        for a, b, count in left.pop(p.name, ()):
            n = text.count(a)
            if not n or count and n != count:
                sys.exit('gba_reads: %s: a pattern matches %d times: %s' % (p.name, n, a[:80]))
            text = text.replace(a, b)
            rep.bump('accesses outside the GBA\'s memory settled', n)
        if p.name in AIMING:
            text, n = RE_DISTANCE.subn(r'/ (\1 ? \1 : 0x7FFFFFFF)', text)
            rep.bump('divisions by a distance that can be 0', n)
        if p.name == 'hud.c':
            text = RE_FUNCTION.sub(hud, text)
        if 'gCurLevelInfo' in text:
            text = '\n'.join(l if l.startswith('extern') else RE_LEVEL.sub(level, l) for l in text.split('\n'))
        if text != old:
            p.write_text(text)
    if left:
        sys.exit('gba_reads: no such file: %s' % ', '.join(left))
