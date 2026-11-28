/* SPDX-License-Identifier: GPL-3.0-only */
/* x86-64 context switch and new-thread stack setup. L05-W08. System V ABI:
 * only callee-saved registers (rbx rbp r12-r15) need saving across a
 * voluntary switch; caller-saved ones are dead at the call site. */
#include <ax/sched.h>

void ax_thread_tramp(void);              /* asm below */
void ax_sched_thread_begin(void);        /* sched.c: reap + enable irqs on first run */

__asm__(
".text\n"
".globl ax_ctx_switch\n"
".type ax_ctx_switch,@function\n"
"ax_ctx_switch:\n"
"	pushq %rbp\n"
"	pushq %rbx\n"
"	pushq %r12\n"
"	pushq %r13\n"
"	pushq %r14\n"
"	pushq %r15\n"
"	movq %rsp, (%rdi)\n"
"	movq %rsi, %rsp\n"
"	popq %r15\n"
"	popq %r14\n"
"	popq %r13\n"
"	popq %r12\n"
"	popq %rbx\n"
"	popq %rbp\n"
"	ret\n"
".size ax_ctx_switch,.-ax_ctx_switch\n"
/* First code a new thread runs (reached by the `ret` above). r12 = entry, r13 = arg. */
".globl ax_thread_tramp\n"
".type ax_thread_tramp,@function\n"
"ax_thread_tramp:\n"
"	call ax_sched_thread_begin\n"
"	movq %r13, %rdi\n"
"	call *%r12\n"
"	xorl %edi, %edi\n"
"	call ax_thread_exit\n"
"	ud2\n"
".size ax_thread_tramp,.-ax_thread_tramp\n"
);

uint64_t ax_ctx_prepare(void *stack_base, size_t stack_size, void (*entry)(void *), void *arg)
{
	/* Layout from the top (16-byte aligned): [top-8] = ax_thread_tramp (popped by
	 * `ret`, leaving rsp%16==0 as the ABI wants before `call`), then rbp, rbx,
	 * r12, r13, r14, r15 below it in the order ax_ctx_switch pops them. */
	uint64_t top = ((uint64_t)(uintptr_t)stack_base + stack_size) & ~15ULL;
	uint64_t *sp = (uint64_t *)(uintptr_t)top;
	*--sp = (uint64_t)(uintptr_t)ax_thread_tramp;
	*--sp = 0;                                   /* rbp */
	*--sp = 0;                                   /* rbx */
	*--sp = (uint64_t)(uintptr_t)entry;          /* r12 */
	*--sp = (uint64_t)(uintptr_t)arg;            /* r13 */
	*--sp = 0;                                   /* r14 */
	*--sp = 0;                                   /* r15 */
	return (uint64_t)(uintptr_t)sp;
}
