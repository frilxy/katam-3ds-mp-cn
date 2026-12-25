@ Luma3DS system calls that libctru has no wrappers for.
@ Register use follows Luma's own sysmodules/rosalina/source/csvc.s.
    .arm
    .section .text.luma_svc, "ax", %progbits
    .align 2

    .global lumaControlMemoryUnsafe
    .type lumaControlMemoryUnsafe, %function
lumaControlMemoryUnsafe:
    str r4, [sp, #-4]!
    ldr r4, [sp, #4]
    svc 0xA3
    ldr r4, [sp], #4
    bx lr

    .global lumaMapProcessMemoryEx
    .type lumaMapProcessMemoryEx, %function
lumaMapProcessMemoryEx:
    push {r4, r5, r6}
    ldr r4, [sp, #12]
    ldr r5, [sp, #16]
    mov r6, r0
    mvn r0, #0xD            @ 0xFFFFFFF2 marks the current argument layout
    svc 0xA0
    pop {r4, r5, r6}
    bx lr

    .global lumaUnmapProcessMemoryEx
    .type lumaUnmapProcessMemoryEx, %function
lumaUnmapProcessMemoryEx:
    svc 0xA1
    bx lr
