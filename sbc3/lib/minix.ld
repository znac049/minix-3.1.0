/*
 * Link script for vlink (cc on the board): an SBC3 Minix program, one image
 * from virtual address 0, text then data, as elf2aout expects. As
 * sbc3/build/prog.ld for GNU ld, which vlink can't read (PHDRS), and with
 * vbcc's section names (CODE, DATA, BSS) as well as gcc's. The C start-off
 * (crtso.o, section .text.head) must come first.
 */
ENTRY(_start)

SECTIONS {
    .text 0 : {
        KEEP(*(.text.head))
        *(.text .text.* CODE)
        *(.rodata .rodata.*)
        *(.eh_frame)            /* in gcc-built objects; not used */
    }
    etext = .;
    _etext = .;

    .data ALIGN(4) : {
        *(.data .data.* DATA)
    }
    edata = .;
    _edata = .;
    .bss ALIGN(4) : {
        __bss_start = .;
        *(.bss .bss.* BSS COMMON)
        . = ALIGN(4);
        __bss_end = .;
    }
    end = .;
    _end = .;

    /* gcc's notes in libc; vlink has no /DISCARD/ */
    .comment 0 : {
        *(.comment)
        *(.note.GNU-stack)
    }
}
