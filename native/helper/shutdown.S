@ The shutdown screen's cave (see "the shutdown screen" in native/helper/shutdown.c): Thumb, linked at libObj.so's own
@ addresses (4.01). It sits in the unused tail of libObj's code mapping (0xed62a0); the call at 0x5b1328 in M_ROOT's
@ ActionHandleToPowerOffEvent (0x5b12e0; bl 0x387aec, before the off reason goes anywhere) is turned into a bl here.
@ r4 = the power-off event (+4: the raw off factor; 7 = OFF_BY_KEY, 8/9 = OFF_BY_APO1/2).
@ For a factor in `mask`: req = factor, ack = 0 (two words in libObj's unused .bss tail, 0xff33c0), then every
@ 10 ms (kernel timers: 10-20 ms) looks at ack: 2 = done; still 0 after 10 rounds = nobody there; 1 = showing,
@ wait on, at most 600 rounds. Then req = 0 and on to 0x387aec.
@ Built into native/helper/shutdown.c as bytes (sdcave):
@   llvm-mc -triple=thumbv7-linux-gnueabi -filetype=obj shutdown.S -o shutdown.o
@   ld.lld -Ttext=0xed62a0 --defsym=orig=0x387aec --defsym=data=0xff33c0 -o shutdown.elf shutdown.o
@   llvm-objcopy -O binary --only-section=.text shutdown.elf shutdown.bin
	.syntax unified
	.arch armv7-a
	.eabi_attribute Tag_CPU_arch, 10
	.eabi_attribute Tag_THUMB_ISA_use, 2
	.thumb
	.text
	.globl cave
	.thumb_func
cave:
	push	{r0-r5, r7, lr}		@ 8 words
	ldr	r2, [r4, #4]
	ldr	r3, mask
	movs	r0, #1
	lsls	r0, r2			@ 1 << factor (0 for 32 and up)
	tst	r0, r3
	beq	out
	ldr	r5, dataoff
1:	add	r5, pc
	movs	r1, #0
	str	r1, [r5, #4]		@ ack = 0
	str	r2, [r5]		@ req = factor
	movs	r3, #0
wait:	adr	r0, ts
	movs	r1, #0
	movs	r7, #162		@ nanosleep
	svc	#0
	adds	r3, #1
	ldr	r1, [r5, #4]
	cmp	r1, #2
	beq	done
	cmp	r1, #0
	bne	2f
	cmp	r3, #10			@ nobody answered
	bhs	done
	b	wait
2:	cmp.w	r3, #600		@ showing: at most 600 rounds
	blo	wait
done:	movs	r1, #0
	str	r1, [r5]		@ req = 0
out:	pop	{r0-r5, r7, lr}
	b.w	orig
	.balign	4
ts:	.word	0, 10000000		@ 10 ms
mask:	.word	0x380			@ factors 7, 8, 9
dataoff: .word	data - (1b + 4)
