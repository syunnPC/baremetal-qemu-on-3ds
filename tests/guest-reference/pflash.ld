/* SPDX-License-Identifier: GPL-2.0-or-later */

ENTRY(_start)

SECTIONS
{
    .text 0 : { *(.text.start) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .bss 0x40100000 (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.*)
        . = ALIGN(4);
        __bss_end = .;
    }
}
