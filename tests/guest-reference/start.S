/* SPDX-License-Identifier: GPL-2.0-or-later */
.section .text
.global _start
.type _start, %function
_start:
#if defined(__arm__)
    ldr sp, =0x40fffff0
    bl guest_main
1:  b 1b
#else
    li sp, 0x80fffff0
    call guest_main
1:  j 1b
#endif
