@ Long file names on the SD card, Sony Fsys's part (libInfraFsys.so 4.01, 374316 bytes, linked at its own addresses;
@ see "long file names" in native/helper/codepatch.c): its path parser, fsys_CreatePathInfo (0x19250). The cave sits at
@ 0x59198, past the end of the code in the last code page: there the code mapping holds a copy of the start of the
@ data segment that nothing reads (the data mapping of that page is a copy of its own, written by the relocations:
@ checked on the camera, 2026-12-16). The other sections are the call sites, each one aligned word; the stub
@ sections only name Sony's places for the linker (not written). Built into native/helper/codepatch.c as words:
@   llvm-mc -triple=thumbv7-linux-gnueabi -filetype=obj longnames-fsys.S -o lnfs.o
@   ld.lld -T longnames-fsys.ld -o lnfs.elf lnfs.o
@ The parser copies the path into PathInfo + 8 (every caller has 0x54 bytes), one component at a time, with a
@ position (r3) into a table of what may come where: 8 name characters, '.', 3 more. Past the 12th it started a
@ component anew without a separator and without any bound (the table stopped it before). Ours: the table lets
@ any character come anywhere (codepatch.c), the position stays at 12 for a long name, and the copy stops (path not
@ valid) once it reaches PathInfo + 0x50 (at most 3 bytes go in between two checks: '.', and a two-byte
@ Shift-JIS character). r6: where the next byte goes, r11: the PathInfo, r10 free here (loaded anew before use).
	.syntax unified
	.arch armv7-a
	.thumb
	.section .cave,"ax"
	.globl plen
	.thumb_func
plen:					@ b.w from 0x192f8 (cmp r3, #12; bhi 0x1934c): r3 = the next position
	cmp	r3, #12
	it	hi
	movhi	r3, #12
	sub.w	r10, r6, r11
	cmp.w	r10, #0x50
	bhi.w	pfail
	b.w	pnextld
	.globl pdot
	.thumb_func
pdot:					@ b.w from 0x1932c (movs r3, #9; ldrb r1, [r5]): after a '.', checked too
	movs	r3, #9			@ (a run of dots went on unchecked)
	sub.w	r10, r6, r11
	cmp.w	r10, #0x50
	bhi.w	pfail
	ldrb	r1, [r5]
	b.w	pchar
@ A name starting with '.' (".Trash-1000"): Sony's took a leading '.' only as "." or "..". Ours: a '.' followed by
@ a name character (or a Shift-JIS lead byte) starts a name like any other (not after "..", which Sony's took as
@ the parent already). r0 = the next character's class, r3 = 0, r5 -> the next character.
	.globl pldot
	.thumb_func
pldot:					@ b.w from 0x19414 (ands r2, r0, #1)
	tst	r0, #1			@ Sony's: "." at the end
	beq	1f
	movs	r2, #1
	strb	r3, [r6], #1
	b.w	pdone
1:	tst	r0, #0x30
	beq	2f
	ldrb	r1, [r5, #-2]		@ "..x": the ".." went up a directory already; Sony's: not valid
	cmp	r1, #0x2e
	beq	2f
	movs	r1, #0x2e
	strb	r1, [r6], #1
	movs	r3, #1
	movs	r0, #2			@ the classes so far: '.'
	b.w	pnextld
2:	movs	r2, #0			@ Sony's: not valid
	b.w	pret

	.section .s192f8,"ax"
	b.w	plen
	.section .s1932c,"ax"
	b.w	pdot
	.section .s19414,"ax"
	b.w	pldot

@ ---- Sony's (not written) ----
	.section .t192fc,"ax"
	.thumb_func
pnextld: nop				@ ldrb r1, [r5] and on
	.thumb_func
pchar:	nop				@ 0x192fe: the character in r1
	.section .t19370,"ax"
	.thumb_func
pdone:	nop				@ the end: valid (r2 = 1)
	.section .t19386,"ax"
	.thumb_func
pret:	nop				@ return r2
	.section .t19422,"ax"
	.thumb_func
pfail:	nop				@ movs r2, #0; return
