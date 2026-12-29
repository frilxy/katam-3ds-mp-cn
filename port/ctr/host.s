@ Small helpers for app.c. ARM state, VFP hard-float ABI.
    .arch armv6k
    .fpu vfpv2
    .arm

@ void ctr_call_on(void (*fn)(void), u32 *stack_top)
    .section .text.ctr_call_on,"ax",%progbits
    .align 2
    .global ctr_call_on
    .type ctr_call_on,%function
ctr_call_on:
    .fnstart
    .save {r4, lr}
    push  {r4, lr}
    .setfp r4, sp
    mov   r4, sp
    mov   sp, r1
    blx   r0
    mov   sp, r4
    pop   {r4, pc}
    .fnend
    .size ctr_call_on, .-ctr_call_on

@ void ctr_copy32(void *dst, const void *src, u32 bytes)
@ Whole 32-byte cache lines, both pointers 4-byte aligned, no overlap.
    .section .text.ctr_copy32,"ax",%progbits
    .align 5
    .global ctr_copy32
    .type ctr_copy32,%function
ctr_copy32:
    .fnstart
    .save {r4-r10, lr}
    push  {r4-r10, lr}
    subs  r2, r2, #32
    blt   2f
1:  pld   [r1, #96]
    ldmia r1!, {r3-r10}
    subs  r2, r2, #32
    stmia r0!, {r3-r10}
    bge   1b
2:  pop   {r4-r10, pc}
    .fnend
    .size ctr_copy32, .-ctr_copy32

@ u32 ctr_any_set(u32 address, u32 bytes): not 0 if a word of these 32-byte lines is not 0.
@ In assembly because the address is 0, which a C compiler may treat as impossible.
    .section .text.ctr_any_set,"ax",%progbits
    .align 5
    .global ctr_any_set
    .type ctr_any_set,%function
ctr_any_set:
    .fnstart
    .save {r4-r10, lr}
    push  {r4-r10, lr}
    mov   lr, #0
1:  pld   [r0, #96]
    ldmia r0!, {r3-r10}
    orr   r3, r3, r4
    orr   r5, r5, r6
    orr   r7, r7, r8
    orr   r9, r9, r10
    orr   r3, r3, r5
    orr   r7, r7, r9
    orr   lr, lr, r3
    orr   lr, lr, r7
    subs  r1, r1, #32
    bgt   1b
    mov   r0, lr
    pop   {r4-r10, pc}
    .fnend
    .size ctr_any_set, .-ctr_any_set

@ void ctr_clear(u32 address, u32 bytes): whole 32-byte lines
    .section .text.ctr_clear,"ax",%progbits
    .align 2
    .global ctr_clear
    .type ctr_clear,%function
ctr_clear:
    mov   r2, #0
    mov   r3, #0
1:  stmia r0!, {r2, r3}
    subs  r1, r1, #8
    bgt   1b
    bx    lr
    .size ctr_clear, .-ctr_clear

@ void *memcpy(void *dst, const void *src, size_t bytes), for the whole program in place of the C library's, which copies 16
@ bytes in 12 instructions without a preload, and one byte at a time unless both ends are word aligned.
@ Whole cache lines with a preload when both ends can be word aligned together,
@ words for the rest, bytes only for the first and last few and for ends that cannot be aligned together.
@ Copies upwards, like the C version it replaces. No unaligned access. r0 is never written: it is the result.
    .section .text.memcpy,"ax",%progbits
    .align 5
    .global memcpy
    .type memcpy,%function
memcpy:
    .fnstart
    .cantunwind
    mov   ip, r0
    cmp   r2, #8
    blo   7f
    eor   r3, r0, r1
    tst   r3, #3
    bne   6f
0:  tst   ip, #3                @ bytes up to a word border; at least 8 are left
    ldrneb r3, [r1], #1
    subne r2, r2, #1
    strneb r3, [ip], #1
    bne   0b
    subs  r2, r2, #32
    blo   3f
    push  {r4-r10}
2:  pld   [r1, #96]
    ldmia r1!, {r3-r10}
    subs  r2, r2, #32
    stmia ip!, {r3-r10}
    bhs   2b
    pop   {r4-r10}
3:  adds  r2, r2, #28           @ r2 = bytes left - 4
    blo   5f
4:  ldr   r3, [r1], #4
    subs  r2, r2, #4
    str   r3, [ip], #4
    bhs   4b
5:  adds  r2, r2, #4            @ 0 to 3 left
    bxeq  lr
7:  cmp   r2, #0
    bxeq  lr
8:  ldrb  r3, [r1], #1
    subs  r2, r2, #1
    strb  r3, [ip], #1
    bne   8b
    bx    lr
6:  tst   r3, #1                @ the ends differ in their low bits: halfwords if both are even or both odd
    bne   8b
    tst   ip, #1
    ldrneb r3, [r1], #1
    subne r2, r2, #1
    strneb r3, [ip], #1
    subs  r2, r2, #2
61: ldrh  r3, [r1], #2
    subs  r2, r2, #2
    strh  r3, [ip], #2
    bhs   61b
    adds  r2, r2, #2
    bne   8b
    bx    lr
    .fnend
    .size memcpy, .-memcpy
