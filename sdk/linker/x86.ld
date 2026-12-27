ENTRY(_start)
OUTPUT_FORMAT(elf32-i386)

PHDRS {
    text PT_LOAD FLAGS(0x10000005);
    constants PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS {
    . = 0x40000000;
    .text : { *(.text .text.*) } :text
    .plt : { *(.plt .plt.*) } :text
    /* The loader needs all link metadata before the first instruction.
       Constant data can be passed directly to syscalls, even when cold. */
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) } :constants
    .dynsym : { *(.dynsym) } :constants
    .dynstr : { *(.dynstr) } :constants
    .hash : { *(.hash) } :constants
    .gnu.hash : { *(.gnu.hash) } :constants
    .gnu.version : { *(.gnu.version) } :constants
    .gnu.version_r : { *(.gnu.version_r) } :constants
    .rel.plt : { *(.rel.plt) } :constants
    . = ALIGN(4096);
    .data : { *(.data .data.*) *(.got .got.*) } :data
    .dynamic : { *(.dynamic) } :data :dynamic
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.comment) *(.eh_frame) *(.note.*) }
}
