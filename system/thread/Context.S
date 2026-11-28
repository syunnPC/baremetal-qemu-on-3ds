/* SPDX-License-Identifier: GPL-2.0-or-later */
.syntax unified
.arm
.text
.align 2

.global ctr_thread_switch
.type ctr_thread_switch, %function
ctr_thread_switch:
    stmia r0, {r4-r11, sp, lr}
    ldmia r1, {r4-r11, sp, lr}
    mov r3, #0
    mcr p15, 0, r3, c7, c10, 5
    str r3, [r2]
    sev
    bx lr
.size ctr_thread_switch, . - ctr_thread_switch

.global ctr_context_switch
.type ctr_context_switch, %function
ctr_context_switch:
    stmia r0, {r4-r11, sp, lr}
    ldmia r1, {r4-r11, sp, lr}
    mov r0, r2
    bx lr
.size ctr_context_switch, . - ctr_context_switch

.global __aeabi_read_tp
.type __aeabi_read_tp, %function
__aeabi_read_tp:
    mrc p15, 0, r0, c0, c0, 5
    and r0, r0, #3
    ldr r12, =CtrThreadPointer
    ldr r0, [r12, r0, lsl #2]
    bx lr
.size __aeabi_read_tp, . - __aeabi_read_tp
.ltorg

.section .note.GNU-stack,"",%progbits
