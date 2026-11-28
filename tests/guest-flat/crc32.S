/* SPDX-License-Identifier: GPL-2.0-or-later */
.syntax unified
.arm
.text
entry:
    adr     r1, payload
    mov     r2, #9
    ldr     r5, polynomial
    mvn     r0, #0
byte:
    ldrb    r3, [r1], #1
    eor     r0, r0, r3
    mov     r4, #8
bit:
    tst     r0, #1
    mov     r0, r0, lsr #1
    eorne   r0, r0, r5
    subs    r4, r4, #1
    bne     bit
    subs    r2, r2, #1
    bne     byte
    mvn     r0, r0
    mov     r6, #0x100
    str     r0, [r6]
    ldr     r7, [r6]
    svc     #0
.align 2
polynomial:
    .word   0xedb88320
payload:
    .ascii  "123456789"
