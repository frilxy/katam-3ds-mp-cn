@ Between the original GBA assembly and C compiled for the 3DS.
@
@ The GBA compiler passes signed 8 and 16 bit arguments with the upper bits
@ clear and lets the called function sign-extend them. The 3DS ABI expects the
@ caller to have done it. So calls from the original assembly to C functions
@ with such parameters go through the functions below: the Makefile renames
@ the reference in the assembly objects to gba_<name>.
    .syntax unified
    .text
    .arm

    .macro glue name
    .align 2
    .global gba_\name
    .type gba_\name, %function
gba_\name:
    .endm

    glue ArcTan2                    @ (s16, s16)
    sxth r0, r0
    sxth r1, r1
    b ArcTan2

    glue ObjectSetFunc              @ (void *, s16, void *)
    sxth r1, r1
    b ObjectSetFunc

    glue sub_08097E9C               @ (struct ObjectBase *, s8, s8)
    sxtb r1, r1
    sxtb r2, r2
    b sub_08097E9C

    glue ObjectSetBounds            @ (struct ObjectBase *, s8, s8, s8, s8)
    ldrsb ip, [sp]
    sxtb r1, r1
    sxtb r2, r2
    sxtb r3, r3
    str ip, [sp]
    b ObjectSetBounds

    glue sub_0803E2B0               @ (struct ObjectBase *, s8, s8, s8, s8)
    ldrsb ip, [sp]
    sxtb r1, r1
    sxtb r2, r2
    sxtb r3, r3
    str ip, [sp]
    b sub_0803E2B0

@ agbcc's helpers for calls through a pointer.
    .macro via reg
    .align 2
    .global _call_via_\reg
    .type _call_via_\reg, %function
_call_via_\reg:
    bx \reg
    .endm
    via r1
    via r2
    via r3
    via r4
    via r5
    via r6
