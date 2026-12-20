/* The port's UI images (src/assets),
 * linked in so ui.c can serve them as files. Paths are found through
 * the -I src include path. */
    .section .rodata.sf_assets, "a"

    .macro asset name, file
    .balign 4
    .global sf_asset_\name, sf_asset_\name\()_end
sf_asset_\name:
    .incbin "\file"
sf_asset_\name\()_end:
    .endm

    asset controls_help, "assets/controls_help.png"
    asset controls_title, "assets/controls_title.png"
    asset pause_controls, "assets/pause_controls.png"
    asset pause_selected, "assets/pause_selected.png"
    asset watermark, "assets/watermark.png"
    asset cursor, "assets/cursor.rgba"

    .section .note.GNU-stack, "", %progbits
