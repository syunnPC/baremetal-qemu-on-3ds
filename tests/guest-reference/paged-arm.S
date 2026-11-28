/* SPDX-License-Identifier: GPL-2.0-or-later */

.syntax unified
.arm
.section .text
.global _start

_start:
    bl verify_memory_node
    ldr r4, =0x5f7ff000
    ldr r5, =0x5f77f000
    ldr r6, =0x5ffff000
    ldr r8, =0x5f6ff100
    ldr r9, =0xa5a55a5a
    ldr r1, [r8]
    cmp r1, r9
    bne fail
    ldr r1, [r4]
    cmp r1, #0
    bne fail
    ldr r1, [r6]
    cmp r1, #0
    bne fail

    ldr r1, =0xe3a00029
    str r1, [r4]
    ldr r1, =0xe12fff1e
    str r1, [r4, #4]
    blx r4
    cmp r0, #41
    bne fail

    add r7, r4, #64
    ldrex r1, [r7]
    cmp r1, #0
    bne fail
    ldr r2, =0x12345678
    strex r1, r2, [r7]
    cmp r1, #0
    bne fail

    str r2, [r5]
    str r2, [r6]
    ldr r1, [r7]
    cmp r1, r2
    bne fail
    blx r4
    cmp r0, #41
    bne fail

    ldr r1, =0xe3a0002a
    str r1, [r4]
    dsb sy
    isb sy
    ldr r1, [r5]
    cmp r1, r2
    bne fail
    blx r4
    cmp r0, #42
    bne fail
    ldr r1, [r6]
    cmp r1, r2
    bne fail
    ldr r1, [r8]
    cmp r1, r9
    bne fail

    ldr r1, [r5]
    cmp r1, r2
    bne fail
    mov r1, #0
    str r1, [r5]
    blx r4
    cmp r0, #42
    bne fail
    ldr r1, [r5]
    cmp r1, #0
    bne fail

    ldr r0, =pass_message
    b print

verify_memory_node:
    ldr r0, =0x40000000
    ldr r1, [r0]
    ldr r2, =0xedfe0dd0
    cmp r1, r2
    bne fail
    ldr r1, [r0, #36]
    rev r1, r1
    cmp r1, #0x10000
    bhi fail
    cmp r1, #28
    blo fail
    ldr r2, [r0, #8]
    rev r2, r2
    add r0, r0, r2
    add r1, r0, r1
    sub r1, r1, #28
1:
    cmp r0, r1
    bhi fail
    ldr r2, [r0], #4
    cmp r2, #0x03000000
    bne 1b
    ldr r2, [r0]
    cmp r2, #0x10000000
    bne 1b
    ldr r2, [r0, #8]
    cmp r2, #0
    bne 1b
    ldr r2, [r0, #12]
    cmp r2, #0x40
    bne 1b
    ldr r2, [r0, #16]
    cmp r2, #0
    bne 1b
    ldr r2, [r0, #20]
    cmp r2, #0x20
    bne 1b
    bx lr

fail:
    ldr r0, =fail_message

print:
    ldr r1, =0x09000000
1:
    ldrb r2, [r0], #1
    cmp r2, #0
    strbne r2, [r1]
    bne 1b
2:
    wfi
    b 2b

pass_message:
    .asciz "ARM PAGED RAM PASS\n"
fail_message:
    .asciz "ARM PAGED RAM FAILED\n"

.section .note.GNU-stack, "", %progbits
