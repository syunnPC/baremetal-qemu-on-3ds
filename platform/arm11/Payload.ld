/* SPDX-License-Identifier: GPL-2.0-or-later */

ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x21500000;
    .text : { KEEP(*(.text.start)) *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    .ARM.extab : { *(.ARM.extab*) } :text
    .ARM.exidx : { *(.ARM.exidx*) } :text

    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } :data

    .stack (NOLOAD) : {
        . = ALIGN(8);
        . += 64K;
        __stack_top = .;
    } :data

    ASSERT(__stack_top <= 0x24000000, "Payload exceeds original 3DS FCRAM")

    /DISCARD/ : { *(.note.GNU-stack) }
}
