@ Long file names on the SD card, FuFsys's part (libInfraFuFsys.so 4.01, 32044 bytes, linked at its own addresses;
@ see "long file names" in native/helper/codepatch.c). The cave sits in the zeros past the end of the file in its last code
@ page (0x7d2c..0x7fff); the other sections are the call sites, each one aligned word. The stub sections only name
@ Sony's functions for the linker (not written). Built into native/helper/codepatch.c as words (old and new, against the file):
@   llvm-mc -triple=thumbv7-linux-gnueabi -filetype=obj longnames-fufsys.S -o lnfu.o
@   ld.lld -T longnames.ld -o lnfu.elf lnfu.o
	.syntax unified
	.arch armv7-a
	.thumb

@ ---- getattr (0x4ed0): a name longer than 8.3 ----
@ Sony's name helper (0x4022) gives -36 for a name over 12 characters and leaves the name empty; getattr went on
@ to look that up in its per-directory list (13-byte names), never finding it. Ours: such a name is looked up on
@ its own, Fsys_FindFirst with the whole path (r7+0xc: the device path and the converted one) into find data of
@ its own on the stack (0x828 bytes; the FuFsys thread has 2 MB), its entry copied where getattr's list lookup
@ puts a hit (0x1b018, as at 0x5322), and on into Sony's stat making (0x551e: r4 the stat, r5 = 0; getattr's
@ epilogue sets sp from r7). Not getattr's own find data (at [0x1b014]): the list goes on from that with
@ Fsys_FindNext at a later lookup, and a FindFirst that found nothing leaves it without its volume: FindNext then
@ read through a NULL pointer (im.elf died, the camera restarted: 2026-12-16). A name that can't be one (-2) is
@ "not found" (the list holds long names as "", see ncopy).
	.section .cave,"ax"
	.globl gname
	.thumb_func
gname:					@ bl from 0x504c: r0 = name buffer (r7+0x120), r1 = converted path
	push	{r4, lr}
	bl	sony_name
	cbz	r0, 9f
	adds	r4, r0, #36
	beq	1f
	mvn	r5, #1			@ -2: ENOENT
	b.w	getattr_out
9:	pop	{r4, pc}
1:	sub.w	sp, sp, #0x830		@ our find data
	add.w	r0, r7, #0xc
	movs	r1, #0x80
	mov	r2, sp
	blx	Fsys_FindFirst
	bl	errmap			@ 0 or -errno
	cbz	r0, 3f
	mov	r5, r0
	b.w	getattr_out
3:	ldr	r4, foundoff
gpc:	add	r4, pc			@ 0x1b018: getattr's found entry
	movs	r2, #8			@ the find data: +8..+0x26 the entry
4:	ldrb	r0, [sp, r2]
	strb	r0, [r4, r2]
	adds	r2, #1
	cmp	r2, #0x27
	bne	4b
	mov	r4, r10			@ the stat (kept in r10 at 0x5036)
	movs	r5, #0
	b.w	getattr_stat

@ ---- the list's names: no stray NUL ----
@ Sony's list fill (0x5190, 0x52ba, 0x546c): strncpy(entry, found, 13), then entry[strlen(found)] = 0, which for a
@ long name wrote a zero up to ~255 bytes on, into later entries (or past the list). Ours: a found name over 12
@ characters goes in as "" (no query is "": gname). ncopy replaces the strncpy and the strlen after it (ldr r0, [rX];
@ blx strlen: 6 bytes, returning past them with the length in r0); nlen replaces only the strlen (0x52c0).
	.globl ncopy
	.thumb_func
ncopy:
	push	{r4, lr}
	mov	r4, r1
	blx	strncpy
	mov	r0, r4
	blx	strlen
	cmp	r0, #12
	it	hi
	movhi	r0, #0
	pop	{r4, lr}
	adds	lr, lr, #6
	bx	lr
	.globl nlen
	.thumb_func
nlen:
	push	{r4, lr}
	blx	strlen
	cmp	r0, #12
	it	hi
	movhi	r0, #0
	pop	{r4, pc}

@ ---- rename (0x4c4e): to a long name, and only within its directory ----
@ FuFsys hands Fsys_Rename the new name alone (PrFILE2 renames within the directory and checks the name itself),
@ made with the name helper into a 14-byte buffer (r7+0x140): -36 for a name over 12 characters. Ours: -36 counts
@ as fine (rname), and the name handed over is the last component of the converted new path (r7+0xdc, made just
@ before with the same tables: for an 8.3 name the same bytes; rnew). A new path in another directory gets -18
@ (EXDEV), as for a move to another file system, so mv and the like copy and delete instead: Sony's renamed the
@ file in its own directory under the new name (mv A.TXT DCIM/B.TXT made B.TXT in the root). Both paths are
@ converted (r7+0x98 the old one), so the same directory is the same bytes.
	.globl rname
	.thumb_func
rname:					@ bl from 0x4cb8 (bl 0x4022)
	push	{r4, r5, r6, lr}
	bl	sony_name
	adds	r4, r0, #36
	it	eq
	moveq	r0, #0
	cbnz	r0, 9f
	add.w	r0, r7, #0x98
	bl	dirlen
	mov	r5, r0
	add.w	r0, r7, #0xdc
	bl	dirlen
	cmp	r0, r5
	bne	8f
	add.w	r1, r7, #0x98
	add.w	r2, r7, #0xdc
1:	cbz	r5, 7f
	ldrb	r3, [r1], #1
	ldrb	r6, [r2], #1
	subs	r5, #1
	cmp	r3, r6
	beq	1b
8:	mvn	r0, #17			@ -18: EXDEV
	pop	{r4, r5, r6, pc}
7:	movs	r0, #0
9:	pop	{r4, r5, r6, pc}
	.thumb_func
dirlen:					@ r0 = a path -> r0 = its length up to and with its last separator
	mov	r2, r0
	mov	r1, r0
1:	ldrb	r3, [r2], #1
	cbz	r3, 2f
	cmp	r3, #0x5c
	it	eq
	moveq	r1, r2
	cmp	r3, #0x2f
	it	eq
	moveq	r1, r2
	b	1b
2:	subs	r0, r1, r0
	bx	lr
	.globl rnew
	.thumb_func
rnew:					@ bl from 0x4d20 (add.w r1, r7, #0x140): r1 = the new name
	push	{r0, lr}
	add.w	r0, r7, #0xdc
	bl	dirlen
	add.w	r1, r7, #0xdc
	add	r1, r0
	pop	{r0, pc}
@ ---- mkdir (0x4e62): "too long" said as such ----
@ Fsys_Mkdir refuses a path over 62 characters as written for Fsys ("A:\..."; seen from Linux: a new directory's
@ path over 60), as "invalid path" (0x80000041), which FuFsys says as ENOENT, as for a character that can't be in
@ a name. Ours: that answer for a path over 60 characters (the converted one, r7+0x4c) is -36 (ENAMETOOLONG),
@ returned past Sony's mapping of Fsys's answers (bl 0x3df8 at 0x4ec0).
	.globl mkd
	.thumb_func
mkd:					@ bl from 0x4ebc (blx Fsys_Mkdir): r0 = the whole path
	push	{r4, lr}
	blx	Fsys_Mkdir
	movw	r1, #0x41
	movt	r1, #0x8000
	cmp	r0, r1
	bne	9f
	mov	r4, r0
	add.w	r0, r7, #0x4c
	blx	strlen
	cmp	r0, #60
	mov	r0, r4
	bls	9f
	mvn	r0, #35			@ -36
	pop	{r4, lr}
	adds	lr, lr, #4
	bx	lr
9:	pop	{r4, pc}
	.p2align 2
foundoff: .word	found - (gpc + 4)

@ ---- the call sites ----
	.section .s3e80,"ax"		@ the path converter: over 65 characters, -36 at once (Sony's parsed on anyway)
	cmp	r0, #0x41
	it	hi
	bhi.w	ret36
	.section .s504c,"ax"
	bl	gname
	.section .s5190,"ax"
	bl	ncopy
	.section .s52c0,"ax"
	bl	nlen
	.section .s546c,"ax"
	bl	ncopy
	.section .s4cb8,"ax"
	bl	rname
	.section .s4d20,"ax"
	bl	rnew
	.section .s4ebc,"ax"
	bl	mkd

@ ---- Sony's (not written) ----
	.section .t3274,"ax"
	.arm
strncpy: nop
	.section .t3488,"ax"
	.arm
strlen:	nop
	.section .t3574,"ax"
	.arm
Fsys_FindFirst: nop
	.section .t35f8,"ax"
	.arm
Fsys_Mkdir: nop
	.thumb
	.section .t3df8,"ax"
	.thumb_func
errmap:	nop
	.section .t4022,"ax"
	.thumb_func
sony_name: nop
	.section .t407a,"ax"
	.thumb_func
ret36:	nop
	.section .t551e,"ax"
	.thumb_func
getattr_stat: nop
	.section .t5640,"ax"
	.thumb_func
getattr_out: nop
	.section .t1b014,"aw"
findp:	.word	0			@ getattr's find data's address (FuFsys's .bss)
found:	.word	0			@ getattr's found entry (0x1b018)
