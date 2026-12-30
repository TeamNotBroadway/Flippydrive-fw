OUTPUT_FORMAT("elf32-powerpc")
OUTPUT_ARCH(powerpc:common)
ENTRY(_start)

DI = 0xcc006000;

SECTIONS {
    . = 0x80001800;
    .init : { *(.init) }
    .text : { *(.text .text.*) }
    .data : { *(.data) }

    /* The startup clear includes the alignment gap before the 1 KiB stack. */
    __bss_start = .;
    .bss (NOLOAD) : {
        *(.bss .bss.*)
        . = ALIGN(8);
        . += 0x400;
        __crt0stack = .;
    }
    __bss_end = .;
}
