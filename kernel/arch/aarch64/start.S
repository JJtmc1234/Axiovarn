/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * AArch64 bring-up entry (T041). Direct `-kernel` boot: flat Image with the arm64
 * header, MMU off, x0 = DTB physical address, entered at EL1 (EL2 with
 * `-M virt,virtualization=on`). Linked at 0x40200000 (linker.ld).
 * Does: remember x0, drop EL2 -> EL1 if needed, stack, mask DAIF, VBAR, clear
 * BSS, call arch_a64_main(dtb, entry_el). No MMU, no interrupts, one CPU.
 */

	.section .text.boot, "ax"
	.global _start
_start:
	b	1f			/* code0 */
	.long	0			/* code1 */
	.quad	0			/* text_offset */
	.quad	_end - _start		/* image_size (includes .bss) */
	.quad	0x2			/* flags: little endian, 4K pages */
	.quad	0, 0, 0			/* reserved */
	.long	0x644d5241		/* magic "ARM\x64" */
	.long	0			/* reserved */

1:	mov	x19, x0			/* DTB pointer; callee-saved, kept for main */
	mrs	x20, CurrentEL
	lsr	x20, x20, #2		/* x20 = entry EL */
	cmp	x20, #2
	b.ne	3f

	/* EL2 -> EL1 (AArch64 at EL1), everything untrapped, MMU off. */
	mov	x0, #(1 << 31)		/* HCR_EL2.RW */
	msr	hcr_el2, x0
	mov	x0, #3			/* CNTHCTL_EL2: EL1 may use the physical counter and timer */
	msr	cnthctl_el2, x0
	msr	cntvoff_el2, xzr
	mov	x0, #0x33ff		/* CPTR_EL2: RES1 bits only, no trapping */
	msr	cptr_el2, x0
	msr	hstr_el2, xzr
	movz	x0, #0x0800		/* SCTLR_EL1 reset value: RES1 bits, MMU and caches off */
	movk	x0, #0x30d0, lsl #16
	msr	sctlr_el1, x0
	mov	x0, #0x3c5		/* SPSR_EL2: EL1h, D A I F masked */
	msr	spsr_el2, x0
	adr	x0, 3f
	msr	elr_el2, x0
	eret

3:	adrp	x0, a64_stack_top
	add	x0, x0, :lo12:a64_stack_top
	mov	sp, x0
	msr	daifset, #0xf
	adrp	x0, a64_vectors
	add	x0, x0, :lo12:a64_vectors
	msr	vbar_el1, x0
	isb

	adrp	x1, __bss_start
	add	x1, x1, :lo12:__bss_start
	adrp	x2, __bss_end
	add	x2, x2, :lo12:__bss_end
4:	cmp	x1, x2
	b.hs	5f
	str	xzr, [x1], #8
	b	4b

5:	mov	x0, x19
	mov	x1, x20
	bl	arch_a64_main
6:	wfe
	b	6b

/* VBAR_EL1 table: 16 entries of 0x80 bytes, 0x800 aligned. Entry i loads its index into x0 and
 * joins a64_exc. Order: {sync, irq, fiq, serror} x {current EL SP0, current EL SPx, lower EL A64,
 * lower EL A32}. Nothing returns: the C handler prints a banner and powers off. */
	.balign	2048
	.global a64_vectors
a64_vectors:
	.set	idx, 0
	.rept	16
	.balign	128
	mov	x0, #idx
	b	a64_exc
	.set	idx, idx + 1
	.endr

a64_exc:
	mrs	x1, esr_el1
	mrs	x2, elr_el1
	mrs	x3, far_el1
	bl	a64_exception
7:	wfe
	b	7b

/* Test-only fault sites (used by main.c only when AX_A64_TEST_FAULT is defined). Each faults on its
 * first instruction, so ELR_EL1 must equal the symbol's address. */
	.text
	.global a64_fault_brk
a64_fault_brk:
	brk	#0
	ret
	.global a64_fault_load
a64_fault_load:			/* x0 = address to load from */
	ldr	x0, [x0]
	ret
