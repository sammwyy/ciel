/* Read-only Crystal palette and pixel indices. Layout: desktop/icons.h. */
.section .rodata
.balign 4
.global icon_atlas
.type icon_atlas, @object
icon_atlas:
    .incbin "resources/icons/atlas.bin"
.size icon_atlas, . - icon_atlas
.if (. - icon_atlas) != (256 * 4 + 608 * 256)
    .error "Invalid icon atlas size"
.endif
