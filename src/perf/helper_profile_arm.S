/*
 * The ARMv7 run-time helpers the compiler calls for an integer divide, and
 * strcmp/strncmp, each counting its caller -- a profiling-only object.
 *
 * Not part of any build. perf/memcpy_profile.h has the recipe: this file is
 * assembled on its own and handed to the link of a -DTORIRS_HELPER_PROFILE=1
 * build, where its definitions take the place of the toolchain's builtins
 * (and of libc's strcmp, for the library's own calls). Each stub records
 * __builtin_return_address -- its lr -- with HelperProfile_Note
 * (perf/memcpy_profile.c) and then does the work.
 *
 * The 32-bit divides use the SDIV/UDIV instructions (the integer-divide
 * extension the Moto X's Krait has, which a stock armv7-a build may not
 * assume): this object is for that phone, and a divide by zero answers 0
 * rather than calling __aeabi_idiv0. The 64-bit ones call compiler-rt's
 * __udivmoddi4/__divmoddi4 exactly as its own aeabi_uldivmod.S does.
 *
 * Every stub preserves what the run-time ABI says a helper must: only r0-r3,
 * ip, lr and the flags change -- the NEON registers included.

 *
 * Hidden: the library's calls bind to these directly. Exported, they went
 * through the PLT, and the dynamic linker searches the process's global
 * group -- libc, which has its own __aeabi_idiv and strcmp -- before the
 * library, so the stubs would never have run.
 */
    .syntax unified
    .arch armv7-a
    .fpu neon
    .arch_extension idiv
    .arm
    .text

/* Save what a helper must not change and a C function may, note (lr, kind),
 * restore. The VFP/NEON registers too: a caller of __aeabi_idiv may keep live
 * values in d0-d7 and d16-d31 across the call, since the helper contract
 * lets it, and HelperProfile_Note is an ordinary AAPCS function. */
.macro NOTE kind
    push    {r0-r3, r4, lr}
    vpush   {d0-d7}
    vpush   {d16-d31}
    mov     r0, lr
    mov     r1, #\kind
    bl      HelperProfile_Note
    vpop    {d16-d31}
    vpop    {d0-d7}
    pop     {r0-r3, r4, lr}
.endm

.macro FUNC name
    .globl  \name
    .hidden \name
    .type   \name, %function
    .p2align 2
\name:
.endm

FUNC __aeabi_uidiv
    NOTE    0
    udiv    r0, r0, r1
    bx      lr

FUNC __aeabi_idiv
    NOTE    1
    sdiv    r0, r0, r1
    bx      lr

FUNC __aeabi_uidivmod
    NOTE    2
    udiv    r2, r0, r1
    mls     r1, r2, r1, r0
    mov     r0, r2
    bx      lr

FUNC __aeabi_idivmod
    NOTE    3
    sdiv    r2, r0, r1
    mls     r1, r2, r1, r0
    mov     r0, r2
    bx      lr

FUNC __aeabi_uldivmod
    NOTE    4
    push    {r6, lr}
    sub     sp, sp, #16
    add     r6, sp, #8
    str     r6, [sp]
    bl      __udivmoddi4
    ldr     r2, [sp, #8]
    ldr     r3, [sp, #12]
    add     sp, sp, #16
    pop     {r6, pc}

FUNC __aeabi_ldivmod
    NOTE    5
    push    {r6, lr}
    sub     sp, sp, #16
    add     r6, sp, #8
    str     r6, [sp]
    bl      __divmoddi4
    ldr     r2, [sp, #8]
    ldr     r3, [sp, #12]
    add     sp, sp, #16
    pop     {r6, pc}

FUNC strcmp
    NOTE    6
1:  ldrb    r2, [r0], #1
    ldrb    r3, [r1], #1
    cmp     r2, #1
    cmpcs   r2, r3
    beq     1b
    sub     r0, r2, r3
    bx      lr

FUNC strncmp
    NOTE    7
    cmp     r2, #0
    moveq   r0, #0
    bxeq    lr
    push    {r4}
1:  ldrb    r3, [r0], #1
    ldrb    r4, [r1], #1
    subs    r2, r2, #1
    beq     2f
    cmp     r3, #1
    cmpcs   r3, r4
    beq     1b
2:  sub     r0, r3, r4
    pop     {r4}
    bx      lr

    .section .note.GNU-stack,"",%progbits
