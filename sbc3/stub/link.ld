/*
 * Link script for SBC3 Minix programs: one image from BASE (0 for servers
 * and user programs, SBC3_KERNEL_BASE for the kernel), text segment then
 * data segment, as elf2aout expects. BASE is set with --defsym.
 */
ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);      /* R X */
    data PT_LOAD FLAGS(6);      /* R W */
}

SECTIONS {
    . = BASE;
    .text : {
        KEEP(*(.text.head))
        *(.text .text.*)
    } :text
    .rodata : { *(.rodata .rodata.*) } :text
    _etext = .;

    . = ALIGN(4);
    .data : { *(.data .data.*) } :data
    .bss : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } :data
    _end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu.*) }
}
