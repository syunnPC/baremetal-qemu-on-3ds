/* SPDX-License-Identifier: GPL-2.0-or-later */

.syntax unified
.arch armv6k
.arm

.equ SecondaryStackShift, 14
.equ SecondaryCoreCount, 4

.text
.balign 4
.global CtrArm11Secondary
.type CtrArm11Secondary, %function
CtrArm11Secondary:
    cpsid   aif, #0x13
    mrc     p15, 0, r0, c0, c0, 5
    and     r0, r0, #0xf
    cmp     r0, #SecondaryCoreCount
    bhs     CtrTcgHalt
    ldr     r1, =CtrArm11LaunchMask
    ldr     r1, [r1]
    mov     r2, #1
    tst     r1, r2, lsl r0
    beq     CtrTcgHalt
    add     r0, r0, #1
    ldr     sp, =.Lsecondary_stacks
    add     sp, sp, r0, lsl #SecondaryStackShift
    mov     r0, #1
    bl      CtrArm11EnableMmu
    bl      CtrArm11SecondaryMain
    b       CtrTcgHalt
.ltorg
.size CtrArm11Secondary, . - CtrArm11Secondary

.global CtrArm11EnableMmu
.type CtrArm11EnableMmu, %function
CtrArm11EnableMmu:
    mrc     p15, 0, r1, c1, c0, 1
    cmp     r0, #0
    orrne   r1, r1, #0x20              @ ACTLR.SMP
    biceq   r1, r1, #0x20
    mcr     p15, 0, r1, c1, c0, 1
    mov     r1, #0
    mcr     p15, 0, r1, c7, c5, 4
    mcr     p15, 0, r1, c7, c14, 0      @ Clean and invalidate local data cache
    mcr     p15, 0, r1, c7, c5, 0       @ Invalidate local instruction cache
    mcr     p15, 0, r1, c7, c5, 6
    mcr     p15, 0, r1, c2, c0, 2       @ TTBCR.N = 0
    ldr     r0, =CtrArm11PageTable
    orr     r0, r0, #2                 @ Shareable table walks
    mcr     p15, 0, r0, c2, c0, 0
    mov     r0, #1                     @ Domain 0 uses descriptor permissions
    mcr     p15, 0, r0, c3, c0, 0
    mcr     p15, 0, r1, c8, c7, 0
    mcr     p15, 0, r1, c7, c10, 4
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #0x30000000        @ Use ARMv6 memory attributes and AP bits
    orr     r0, r0, #0x800000          @ Extended page table format
    orr     r0, r0, #0x1000            @ Instruction cache
    orr     r0, r0, #0x5               @ Data cache and MMU
    mcr     p15, 0, r0, c1, c0, 0
    mcr     p15, 0, r1, c7, c5, 4
    bx      lr
.ltorg
.size CtrArm11EnableMmu, . - CtrArm11EnableMmu

.section .bss.secondary_stacks, "aw", %nobits
.balign 32
.Lsecondary_stacks:
    .space SecondaryCoreCount << SecondaryStackShift

.section .note.GNU-stack, "", %progbits
