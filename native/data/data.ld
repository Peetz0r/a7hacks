/* data.ld: the data file, liba7data.so: the arrays of native/helper/picpatch.h and fontpatch.h (about 4.4 MB),
 * which both binaries (liba7hacks.so and liba7research.so) would otherwise carry each. generate/gen.py writes them
 * as picpatch.c and fontpatch.c, here; each part goes at the address its header has (PICDATA, FONTDATA: the same as
 * generate/camera.py DATA_BASE), in an ELF file whose program headers the helper maps them by (see
 * native/helper/data.c). Nothing else goes in: no code, nothing writable. */
PHDRS { pic PT_LOAD; font PT_LOAD; }
SECTIONS {
    .picdata 0x20000000 : { KEEP(*(.picdata)) } :pic
    .fontdata 0x20800000 : { KEEP(*(.fontdata)) } :font
    /DISCARD/ : { *(.text* .data* .bss* .rodata* .comment .ARM.*) }
}
ASSERT(SIZEOF(.picdata) <= 0x800000, "picpatch.c: more than 8 MB, it would run into FONTDATA")
