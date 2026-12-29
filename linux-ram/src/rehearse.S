/* Rehearse a flash boot from FEL: the Android image is already at 0x40007800 as boot0 loads it, kernel at 0x40008000.
 * SMP bit set as boot0 does; CNTFRQ left at 0 as boot0 never sets it and pass a scrambled dtb pointer: the appended dtb must be used. */
	.syntax unified
	.arch armv7-a
	.arm
	.global _start
_start:	cpsid	if
	ldr	r0, =0x020500a0		@ 16 s watchdog, so a hang resets the dongle
	ldr	r1, =0x16aa0001
	str	r1, [r0, #0x14]
	ldr	r1, =0x16aa00b1
	str	r1, [r0, #0x18]
	ldr	r1, =((0xa57 << 1) | 1)
	str	r1, [r0, #0x10]
	mov	r1, #0
	mcr	p15, 0, r1, c14, c0, 0	@ CNTFRQ = 0
	mrc	p15, 0, r3, c1, c0, 0
	bic	r3, r3, #0x1000
	bic	r3, r3, #5
	mcr	p15, 0, r3, c1, c0, 0
	isb
	mrc	p15, 0, r3, c1, c0, 1
	orr	r3, r3, #0x40		@ boot0 sets this too (0x20cf8); without it caches are off and unpacking outlasts the watchdog
	mcr	p15, 0, r3, c1, c0, 1
	mov	r3, #0
	mcr	p15, 0, r3, c7, c5, 0
	mcr	p15, 0, r3, c8, c7, 0
	dsb
	isb
	mov	r0, #0
	mvn	r1, #0
	ldr	r2, =0x41d00000
	ldr	pc, =0x40008000
	.ltorg
