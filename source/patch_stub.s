@ Oxygen - the reset and cheats add-on that "Write with add-ons" puts into a game.
@
@ The same idea as the official Air kernel's gba_reset_cheat_patch.s
@ (ezflash-team/air-kernel, Apache-2.0): the game's first instruction is changed to
@ jump here; this sets the BIOS interrupt vector (0x03007FFC) to ps_irq and goes on to
@ the game's own start. The game's own writes to 0x03007FFC were changed at install to
@ 0x03007FF4, so its interrupt handler is kept there and ps_irq calls it after its work.
@
@ On each VBlank interrupt ps_irq:
@   - L+R+Start (just pressed): back to the Oxygen (if reset is on);
@   - L+R+Select (just pressed): cheats off / on;
@   - writes the cheat bytes (if cheats are on).
@ Differences from the official one: the key combos act once per press (the official one
@ acts on every frame they're held, so L+R+Select flickers), cheats start on, cheat
@ values are kept as runs of bytes (address, count, bytes), and the reset turns off the
@ DMAs, uses the GBA's default cart timing for the cart's registers, calls the BIOS from
@ supervisor mode on the BIOS's own stack, clears IWRAM itself and clears the BIOS's
@ restart flag so the BIOS restarts from the cart.
@ (alpha 5 called the BIOS from the interrupt, on whatever stack the game had set, and had
@ it clear IWRAM: Mario Kart Super Circuit went to a white screen there.)
@
@ This is data: install.c copies it (ps_start .. ps_table) into the game, then appends the
@ cheat runs and a 0 word. All of it is position-independent except ps_ret.
@
@ RAM used (the top of the BIOS area that SoftReset clears and games leave alone,
@ like the official 0x03007FE0): 0x03007FE0 cheats off (bit 0), 0x03007FE4 last keys.

	.section .rodata.addon,"a",%progbits
	.align 2
	.global ps_start, ps_ret, ps_flags, ps_table
	.arm
ps_start:
	mov		r0, #0x04000000
	adr		r1, ps_irq
	str		r1, [r0, #-4]			@ 0x03007FFC (mirror 0x03FFFFFC) = ps_irq
	mov		r1, #0
	str		r1, [r0, #-0x20]		@ cheats on
	str		r1, [r0, #-0x1C]		@ no keys seen yet
	ldr		r0, ps_ret
	bx		r0
ps_ret:
	.word	0						@ the game's start: 0x08000000 + its first branch's target
ps_flags:
	.word	0						@ bit 0: reset on

ps_irq:								@ the BIOS calls this with r0 = 0x04000000; r0-r3 are free
	ldr		r1, [r0, #0x200]		@ IE | IF << 16
	tst		r1, #0x10000			@ a VBlank?
	ldreq	pc, [r0, #-0xC]			@ no: straight to the game's handler (0x03007FF4)
	add		r2, r0, #0x100
	ldrh	r2, [r2, #0x30]			@ keys, 0x04000130 (0 = held)
	ldr		r3, [r0, #-0x1C]
	str		r2, [r0, #-0x1C]
	cmp		r2, r3
	beq		ps_cheats				@ no change since the last frame
	cmp		r2, #0xF7				@ only L+R+Start held
	bne		1f
	ldr		r1, ps_flags
	tst		r1, #1
	bne		ps_reset
1:	cmp		r2, #0xFB				@ only L+R+Select held
	ldreq	r3, [r0, #-0x20]
	eoreq	r3, r3, #1
	streq	r3, [r0, #-0x20]
ps_cheats:
	ldr		r3, [r0, #-0x20]
	tst		r3, #1
	ldrne	pc, [r0, #-0xC]			@ cheats off
	adr		r1, ps_table
	ldr		r2, [r1], #4			@ the first run's address (0 = no cheats)
	cmp		r2, #0
	ldreq	pc, [r0, #-0xC]
	stmfd	sp!, {r4}
ps_run:
	ldr		r3, [r1], #4			@ its byte count
2:	ldrb	r4, [r1], #1
	strb	r4, [r2], #1
	subs	r3, r3, #1
	bne		2b
	add		r1, r1, #3
	bic		r1, r1, #3
	ldr		r2, [r1], #4
	cmp		r2, #0
	bne		ps_run
	ldmfd	sp!, {r4}
	ldr		pc, [r0, #-0xC]

ps_reset:							@ copy the reset to EWRAM (the cart's page is about to change) and run it
	adr		r1, ps_rcode
	adr		r3, ps_rend
	mov		r2, #0x02000000
3:	ldr		r12, [r1], #4
	str		r12, [r2], #4
	cmp		r1, r3
	blt		3b
	mov		pc, #0x02000000

ps_rcode:
	msr		cpsr_c, #0xD3			@ supervisor mode, interrupts off,
	ldr		sp, ps_svcsp			@ on the BIOS's own stack (the game may have moved it)
	mov		r0, #0x04000000
	mov		r1, #0
	str		r1, [r0, #0x208]		@ IME off
	strh	r1, [r0, #0xBA]			@ DMAs off
	strh	r1, [r0, #0xC6]
	strh	r1, [r0, #0xD2]
	strh	r1, [r0, #0xDE]
	add		r2, r0, #0x200
	strh	r1, [r2, #4]			@ WAITCNT = 0: the cart's default timing
	ldr		r1, ps_d200
	ldr		r2, ps_1500
	ldr		r3, ps_9fe
	strh	r1, [r3]				@ the cart's register unlock
	mov		r3, #0x08000000
	strh	r2, [r3]
	add		r3, r3, #0x20000
	strh	r1, [r3]
	add		r3, r3, #0x20000
	strh	r2, [r3]
	ldr		r3, ps_988
	mov		r12, #1
	strh	r12, [r3]				@ page register: the menu (0x0001, as the menu sets it)
	ldr		r3, ps_9fc
	strh	r2, [r3]				@ lock
	mov		r3, #0x03000000			@ IWRAM cleared here, not by the BIOS
	add		r2, r3, #0x7E00			@ (its top 0x200 bytes are the BIOS's)
	mov		r1, #0
4:	str		r1, [r3], #4
	cmp		r3, r2
	blt		4b
	ldr		r3, ps_7ffa
	strb	r1, [r3]				@ the BIOS restarts from the cart
	mov		r0, #0xFC				@ palette, VRAM, OAM, SIO, sound, registers (as the official one)
	swi		0x010000				@ RegisterRamReset
	swi		0x000000				@ SoftReset
ps_d200:	.word	0xD200
ps_1500:	.word	0x1500
ps_9fe:		.word	0x09FE0000
ps_988:		.word	0x09880000
ps_9fc:		.word	0x09FC0000
ps_7ffa:	.word	0x03007FFA
ps_svcsp:	.word	0x03007FE0
ps_rend:
ps_table:							@ the cheat runs go here
