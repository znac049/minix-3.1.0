/*
 * Link script for the SBC3 (68030) kernel: one image at the load address
 * minixboot uses (SBC3_KERNEL_BASE), text then data, as elf2aout expects.
 * start.c wants etext and end.
 */
ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);      /* R X */
    data PT_LOAD FLAGS(6);      /* R W */
}

SECTIONS {
    . = 0x1000;
    .text : {
        KEEP(*(.text.head))
        *(.text .text.*)
    } :text
    .rodata : { *(.rodata .rodata.*) } :text
    etext = .;
    _etext = .;

    . = ALIGN(16);
    .data : { *(.data .data.*) } :data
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
