/*
 * Link script for SBC3 Minix programs (servers, drivers, commands): one
 * image from virtual address 0, text then data, as elf2aout expects. The
 * C start-off (crtso.o, section .text.head) must come first.
 */
ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);      /* R X */
    data PT_LOAD FLAGS(6);      /* R W */
}

SECTIONS {
    . = 0;
    .text : {
        KEEP(*(.text.head))
        *(.text .text.*)
    } :text
    .rodata : { *(.rodata .rodata.*) } :text
    etext = .;
    _etext = .;

    . = ALIGN(4);
    .data : { *(.data .data.*) } :data
    edata = .;
    _edata = .;
    .bss : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } :data
    end = .;
    _end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu.*) }
}
