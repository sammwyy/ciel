/* Keep the number of page-aligned module allocations independent of
 * the number of AML interpreter functions. */
SECTIONS {
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) }
    /DISCARD/ : { *(.comment .note.* .gnu.build.attributes* .eh_frame) }
}
