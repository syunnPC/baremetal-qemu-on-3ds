/* SPDX-License-Identifier: GPL-2.0-or-later */
.syntax unified
.arm
.section .rodata.guest_cases,"a",%progbits
.balign 4

.macro start_case name
.global \name, \name\()_end
\name:
.endm

start_case Flags
    mvn     r0, #0x80000000
    adds    r0, r0, #1
    movvs   r1, #1
    movmi   r2, #2
    movcc   r3, #3
    mvn     r4, #0
    adds    r4, r4, #1
    adc     r4, r4, #0
    moveq   r5, #5
    movcs   r6, #6
    mov     r7, #1
    movs    r7, r7, rrx
    sbc     r8, r5, #3
    svc     #0
Flags_end:

start_case RegShifts
    mov     r0, #32
    mov     r1, #0x80000000
    orr     r1, r1, #1
    movs    r2, r1, lsl r0
    adc     r2, r2, #0
    movs    r3, r1, lsr r0
    adc     r3, r3, #0
    movs    r4, r1, ror r0
    movcs   r5, #5
    add     r0, r0, #1
    movs    r6, r1, lsr r0
    adc     r6, r6, #0
    movs    r7, r1, asr r0
    adc     r8, r8, #0
    mov     r0, #256
    movs    r9, r1, lsl r0
    adc     r10, r10, #0
    svc     #0
RegShifts_end:

start_case Transfers
    adr     r1, .Ldata
    mov     r0, #0x80
    strb    r0, [r1, #1]!
    ldrsb   r2, [r1], #-1
    ldrsh   r3, [r1]
    ldrh    r4, [r1]
    strh    r4, [r1, #2]
    ldr     r5, [r1]
    svc     #0
.Ldata:
    .word   0
Transfers_end:

start_case StoreFetch
    bl      .Ltarget
    mov     r1, r0
    adr     r2, .Ltarget
    ldr     r3, .Lreplacement
    str     r3, [r2]
    bl      .Ltarget
    svc     #0
.Ltarget:
    mov     r0, #1
    bx      lr
.Lreplacement:
    mov     r0, #2
StoreFetch_end:

start_case DataFault
    mov     r0, #0x1000
    add     r0, r0, #8
    mov     r1, #27
    str     r1, [r0, #1]!
    svc     #0
DataFault_end:

start_case Unsupported
    cmp     r0, r0
    svcne   #1
    svc     #1
Unsupported_end:

start_case Infinite
    b       Infinite
Infinite_end:

.section .note.GNU-stack,"",%progbits
