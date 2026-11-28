/* SPDX-License-Identifier: GPL-3.0-only */
/* 256 interrupt entry stubs and common entry/exit. GNU as, AT&T syntax. */

#include <ax/regs_layout.h>

.altmacro

/* The push sequence below must produce exactly struct ax_regs. These checks
 * tie the asm to ax/regs_layout.h (C pins the struct to the same numbers). */
.if AX_REGS_SIZE != 22 * 8
.error "AX_REGS_SIZE must be 22 words"
.endif
.if AX_REGS_CS - AX_REGS_VECTOR != 3 * 8
.error "isr_common reads CS at 24(%rsp) before pushing registers"
.endif
.if AX_REGS_RAX != 14 * 8
.error "rax must be the 15th (last pushed) general register slot"
.endif

/* Stack on entry to ax_isr_common, matching struct ax_regs (low to high):
 * r15 r14 r13 r12 r11 r10 r9 r8 rbp rdi rsi rdx rcx rbx rax
 * vector error_code | rip cs rflags rsp ss (CPU frame) */

.macro ISR_NOERR n
	.align 16
isr_stub_\n:
	pushq $0
	pushq $\n
	jmp isr_common
.endm

.macro ISR_ERR n
	.align 16
isr_stub_\n:
	pushq $\n
	jmp isr_common
.endm

.section .text

.set i, 0
.rept 256
.if (i == 8) || ((i >= 10) && (i <= 14)) || (i == 17) || (i == 21) || (i == 29) || (i == 30)
	ISR_ERR %i
.else
	ISR_NOERR %i
.endif
.set i, i + 1
.endr

isr_common:
	/* From ring 3? CS is at rsp+24 (vector, error, rip, cs). */
	testb $3, 24(%rsp)
	jz 1f
	swapgs
1:
	pushq %rax
	pushq %rbx
	pushq %rcx
	pushq %rdx
	pushq %rsi
	pushq %rdi
	pushq %rbp
	pushq %r8
	pushq %r9
	pushq %r10
	pushq %r11
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	cld
	movq %rsp, %rdi          /* 22 words pushed: rsp is 16-byte aligned */
	call ax_isr_common
	movq %rax, %rsp          /* resume the returned frame (same one normally) */
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %r11
	popq %r10
	popq %r9
	popq %r8
	popq %rbp
	popq %rdi
	popq %rsi
	popq %rdx
	popq %rcx
	popq %rbx
	popq %rax
	addq $16, %rsp           /* drop vector and error code */
	testb $3, 8(%rsp)        /* target frame's CS RPL: ring 3? CS is at rsp+8 */
	jz 2f
	swapgs
2:
	iretq

.macro ISR_ENTRY n
	.quad isr_stub_\n
.endm

.section .rodata
.align 8
.globl ax_isr_stub_table
ax_isr_stub_table:
.set i, 0
.rept 256
	ISR_ENTRY %i
.set i, i + 1
.endr

.section .note.GNU-stack,"",@progbits
