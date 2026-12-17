@ Lock wrapper for libWlanResource's startWlan, stopWlan, wifiPowerOn, loadHostDrivers, initializeWlan, finalizeWlan (ARM mode, position independent).
@ Each entry loads the original function's address and goes to common, which takes flock(LOCK_EX) on the library
@ file (the same lock liba7ssh takes around its own bring-up and teardown), calls the original, and drops the lock.
@ Re-entrant per thread: the owner's tid is kept in the unused word after .bss (startWlan calls initializeWlan itself).
@ Built into native/ssh/a7ssh/sony.c as bytes: clang -target armv7a-linux-gnueabi -c, llvm-objcopy -O binary --only-section=.text.
	.syntax unified
	.arm
	.text
	.globl wrap
wrap:
		ldr	ip, lit_0		@ entry 0 at +0x00, 1 at +0x08 ... 5 at +0x28
		b	common
		ldr	ip, lit_1
		b	common
		ldr	ip, lit_2
		b	common
		ldr	ip, lit_3
		b	common
		ldr	ip, lit_4
		b	common
		ldr	ip, lit_5
		b	common
common:
		push	{r0-r8, lr}		@ 10 words: 8-byte alignment kept
		mov	r8, ip			@ the original
		mov	r7, #224		@ gettid
		svc	#0
		mov	r6, r0
		ldr	r5, lit_data		@ [r5] = owner tid
		mvn	r4, #0			@ r4 = -1: no lock to drop
		ldr	r1, [r5]
		cmp	r1, r6
		beq	call			@ this thread holds it already
		adr	r0, path
		mov	r1, #0x80000		@ O_RDONLY | O_CLOEXEC
		mov	r7, #5			@ open
		svc	#0
		cmp	r0, #0
		blt	call			@ no file: go on unlocked (can't happen: it's this library)
		mov	r4, r0
1:		mov	r0, r4
		mov	r1, #2			@ LOCK_EX
		mov	r7, #143		@ flock
		svc	#0
		cmn	r0, #4			@ -EINTR: again
		beq	1b
		str	r6, [r5]
call:		ldm	sp, {r0-r3}
		blx	r8
		str	r0, [sp]		@ its result, back in r0 at the end
		cmp	r4, #0
		blt	2f
		mov	r1, #0
		str	r1, [r5]		@ no owner
		mov	r0, r4
		mov	r7, #6			@ close: drops the lock
		svc	#0
2:		pop	{r0-r8, pc}
lit_0:		.word	0			@ the originals (with the Thumb bit), filled in when patching
lit_1:		.word	0
lit_2:		.word	0
lit_3:		.word	0
lit_4:		.word	0
lit_5:		.word	0
lit_data:	.word	0			@ the owner word in spare .bss
path:		.asciz	"/usr/lib/libWlanResource.so"
		.balign	4
