/* SPDX-License-Identifier: GPL-2.0-or-later */

ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
    tls PT_TLS FLAGS(4);
}

SECTIONS
{
    . = DEFINED(__ctr_payload_base) ? __ctr_payload_base : 0x21500000;
    .text : { KEEP(*(.text.start)) *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    .ARM.extab : { *(.ARM.extab*) } :text
    .ARM.exidx : {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } :text

    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .preinit_array : {
        __preinit_array_start = .;
        KEEP(*(.preinit_array))
        __preinit_array_end = .;
    } :data
    .init_array : {
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } :data
    .fini_array : {
        __fini_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        __fini_array_end = .;
    } :data

    .tdata : ALIGN(64) {
        __ctr_tls_start = .;
        *(.tdata .tdata.* .gnu.linkonce.td.*)
        __ctr_tls_data_end = .;
    } :data :tls
    .tbss (NOLOAD) : {
        *(.tbss .tbss.* .gnu.linkonce.tb.* .tcommon)
        __ctr_tls_end = .;
    } :data :tls
    __ctr_tls_align = MAX(ALIGNOF(.tdata), ALIGNOF(.tbss));
    ASSERT(__ctr_tls_align <= 64, "TLS template requires alignment above 64 bytes")

    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } :data

    .stack (NOLOAD) : {
        . = ALIGN(8);
        . += 256K;
        __stack_top = .;
    } :data

    .heap (NOLOAD) : {
        . = ALIGN(4096);
        __ctr_host_heap_start = .;
        . = ABSOLUTE(DEFINED(__ctr_payload_limit) ? __ctr_payload_limit : 0x25500000);
        __ctr_host_heap_end = .;
    } :data

    /DISCARD/ : { *(.note.GNU-stack) }
}
