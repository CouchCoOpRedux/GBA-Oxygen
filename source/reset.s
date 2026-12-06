@ Oxygen - starting a game: the official Air kernel's reset routines
@ (ezflash-team/air-kernel, source/reset.s, Apache-2.0), with the names changed
@ and .thumb_func added so C code can call them through interworking.
@
@ SoftReset_now clears IWRAM (all but this routine), copies SoftReset to EWRAM
@ and runs it there: the BIOS SoftReset then starts the cart at 0x08000000,
@ which the kernel has just switched to the game. HardReset is the BIOS's
@ full reset (the boot logo plays). Neither returns.
	.section	.iwram,"ax",%progbits

@ Crash trap, at the very start of IWRAM (0x03000000). Nothing calls it: if the CPU ever
@ jumps here, something went wrong. It notes where it came from in the restart record
@ (diag.c: the free IWRAM just past the program's data, which the start-up code leaves
@ alone), then restarts the menu with the BIOS soft reset, which logs it.
	.code 32
	.global crash_trap
crash_trap:
	ldr		r12, =__data_end__
	add		r12, r12, #15
	bic		r12, r12, #15
	str		lr, [r12, #12]
	str		sp, [r12, #16]
	mrs		r11, cpsr
	str		r11, [r12, #20]
	str		r0, [r12, #24]
	ldr		r11, =0x50415254		@ "TRAP"
	str		r11, [r12, #8]
	mov		r0, #0x04000000
	mov		r1, #0
	str		r1, [r0, #0x208]		@ IME off
	ldr		r0, =0x03007FFA
	strb	r1, [r0]				@ restart from the cart
	msr		cpsr_c, #0xDF			@ system mode, interrupts off
	ldr		sp, =0x03007F00
	swi		0
	.ltorg

	.code 16
keep_from:			@ IWRAM from here to keep_to is kept while the rest is cleared
	.thumb_func
	.global	air_soft_reset
air_soft_reset:
	ldr r1,=air_soft_reset32
	bx  r1
	.code 32
air_soft_reset32:
	adr r1,air_soft
	adr r3,air_soft_end
	mov r2,#0x02000000
	add r2,#0x1000
copy_loop:
	ldr r0,[r1],#4
	str r0,[r2],#4
	cmp r1,r3
	blt copy_loop

	mov		r2,#0x3000000
	ldr		r3,=keep_from
	mov		r0,#0
clearL:
	str		r0,[r2],#+4
	cmp		r2,r3
	blt		clearL

	ldr		r2,=keep_to
	ldr		r3,=0x3008000
	mov		r0,#0
clearL2:
	str		r0,[r2],#+4
	cmp		r2,r3
	blt		clearL2

	mov r0,#0x02000000
	add r0,r0,#0x1000
	add r0,r0,#1
	bx r0
@----------------------------------------------
	.code 16
keep_to:
	.thumb_func
	.global air_ram_reset
air_ram_reset:
	swi		1
	bx		lr
@----------------------------------------------
air_soft:
		ldr		r3, =0x04000208
		mov		r2, #0
		str		r2, [r3, #0]
		ldr		r6, =0x03007F00
		mov		r5,#1
		str		r5, [r6]
		ldr		r6, =0x03007FFA
		mov		r7, #0x0
		str		r7, [r6, #0]
		ldr		r1, =0x03007f00
		mov		sp, r1
		swi		0
@----------------------------------------------
	.thumb_func
	.global	air_hard_reset
air_hard_reset:
	ldr		r3, =0x04000208
	mov		r2, #0
	str		r2, [r3, #0]
	ldr		r1, =0x3007f00
	mov		SP, r1
	swi     0x26

	.align
	.ltorg
air_soft_end:
