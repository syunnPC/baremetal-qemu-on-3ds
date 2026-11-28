/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "CtrMpHandoff.h"

.syntax unified
.arch armv6k
.arm

.text
.align 2
.global Park
.type Park, %function
Park:
    cpsid aif, #0x13
    mrc p15, 0, r0, c0, c0, 5
    and r0, r0, #3
    ldr r1, =CTR_MP_MAILBOX
    cmp r0, #0
    beq .Lprimary

    mov r2, #1
    lsl r2, r2, r0
    tst r2, #TEST_RESPOND_MASK
    bne CtrFirmwareArm11Entry
    tst r2, #TEST_PARKED_MASK
    beq .Lcheck_late
    add r2, r1, r0, lsl #2
    mov r3, #1
    str r3, [r2, #CTR_MP_HANDOFF_PARKED_OFFSET]
    mcr p15, 0, r2, c7, c10, 4
    b .Lhalt
.Lcheck_late:
    tst r2, #TEST_LATE_MASK
    beq .Lhalt
.Lwait_release:
    ldr r2, [r1, #CTR_MP_HANDOFF_RELEASE_OFFSET]
    cmp r2, #0
    bne CtrFirmwareArm11Entry
    wfe
    b .Lwait_release

.Lprimary:
#if TEST_PARKED_MASK != 0
    mov r2, #1
    str r2, [r1, #CTR_MP_HANDOFF_PARKED_OFFSET]
    ldr r3, =(TEST_PARKED_MASK & ~1)
.Lwait_ready:
    ldr r2, [r1, #(CTR_MP_HANDOFF_PARKED_OFFSET + 4)]
    lsl r2, r2, #1
    ldr r0, [r1, #(CTR_MP_HANDOFF_PARKED_OFFSET + 8)]
    orr r2, r2, r0, lsl #2
    ldr r0, [r1, #(CTR_MP_HANDOFF_PARKED_OFFSET + 12)]
    orr r2, r2, r0, lsl #3
    and r2, r2, r3
    cmp r2, r3
    bne .Lwait_ready
    mcr p15, 0, r2, c7, c10, 4
#if TEST_FCRAM_LAYOUT != 0
    mov r2, #CTR_MP_DIAG_VERSION
    str r2, [r1, #(CTR_MP_HANDOFF_SIZE + CTR_MP_DIAG_VERSION_OFFSET)]
    ldr r2, =CTR_MP_DIAG_FCRAM_EXT_READY
    str r2, [r1, #(CTR_MP_HANDOFF_SIZE + CTR_MP_DIAG_FLAGS_OFFSET)]
    mcr p15, 0, r2, c7, c10, 4
#endif
    ldr r2, =CTR_MP_HANDOFF_MAGIC
    str r2, [r1, #CTR_MP_HANDOFF_MAGIC_OFFSET]
    mcr p15, 0, r2, c7, c10, 4
#endif
    b _start

.Lhalt:
    wfe
    b .Lhalt
.ltorg
.size Park, . - Park

.global StartNew3dsSecondaries
.type StartNew3dsSecondaries, %function
StartNew3dsSecondaries:
    bx lr
.size StartNew3dsSecondaries, . - StartNew3dsSecondaries

.global CheckNew3dsFcram
.type CheckNew3dsFcram, %function
CheckNew3dsFcram:
    bx lr
.size CheckNew3dsFcram, . - CheckNew3dsFcram

.section .note.GNU-stack, "", %progbits
