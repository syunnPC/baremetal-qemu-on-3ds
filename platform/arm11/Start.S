/* SPDX-License-Identifier: GPL-2.0-or-later */

.syntax unified
.arch armv6k
.arm

.section .text.start, "ax", %progbits
.global _start
.type _start, %function
_start:
    cpsid   aif, #0x13
    ldr     sp, =__stack_top
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:
    cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b

    bl      CtrTcgMain
    b       CtrTcgHalt
.ltorg
.size _start, . - _start

.global CtrTcgHalt
.type CtrTcgHalt, %function
CtrTcgHalt:
    wfi
    b       CtrTcgHalt
.size CtrTcgHalt, . - CtrTcgHalt

.text
.balign 4
.global ctrboot_tcg_sync_code
.type ctrboot_tcg_sync_code, %function
ctrboot_tcg_sync_code:
    cmp     r0, r1
    bxhs    lr
    bic     r0, r0, #31
    mov     r2, r0
1:
    mcr     p15, 0, r2, c7, c10, 1
    add     r2, r2, #32
    cmp     r2, r1
    blo     1b
    mcr     p15, 0, r2, c7, c10, 4

2:
    mcr     p15, 0, r0, c7, c5, 1
    add     r0, r0, #32
    cmp     r0, r1
    blo     2b
    mcr     p15, 0, r0, c7, c5, 6
    mcr     p15, 0, r0, c7, c10, 4
    mcr     p15, 0, r0, c7, c5, 4
    bx      lr
.size ctrboot_tcg_sync_code, . - ctrboot_tcg_sync_code

.section .note.GNU-stack, "", %progbits
