/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_pf: #PF path (W03 pf.c) + exception fixup table (W12 fixup.c).
 * Owner: L04-W13. Needs the mm tree (ax_aspace_*) and exceptions live.
 * Deliberately NOT tested: a kernel-mode fault on a kernel address (cr2 >= 0x0000800000000000)
 * or on a user address with no fixup entry. Both must panic by design, so they cannot be run
 * as an in-kernel test without ending the boot. They are skipped and reported as SKIP. */
#ifdef AXV_SELFTEST
#include "test_axv.h"
#include <ax/paging.h>
#include <ax/pf.h>
#include <ax/fixup.h>
#include <ax/mm_cpu.h>

#define TARGET 0x400000ull	/* unmapped user address in the kernel space */

static volatile uint64_t h_addr, h_err, h_calls;
static volatile int h_ret;			/* 1 = decline (fall through), 0 = resolved */
static struct ax_aspace *h_map_as;		/* if set, handler demand-maps TARGET's page here */

static int handler(uint64_t addr, uint32_t err, struct ax_regs *r)
{
	(void)r;
	h_addr = addr;
	h_err = err;
	h_calls++;
	if (h_map_as) {
		if (ax_map_alloc(h_map_as, addr & ~0xFFFull, 4096, AX_MAP_USER | AX_MAP_WRITE) != 0)
			return 1;
		return 0;
	}
	return h_ret;
}

/* Result of one fault-guarded byte access. */
struct probe {
	uint64_t ok;		/* 1 = access completed, 0 = resumed at the fixup */
	uint64_t rbx, r12, r13, r14, r15, rsp_before, rsp_after;
};

#define S_RBX 0x1111111111111111ull
#define S_R12 0x1212121212121212ull
#define S_R13 0x1313131313131313ull
#define S_R14 0x1414141414141414ull
#define S_R15 0x1515151515151515ull

/* Read (write=0) or write (write=1) one byte at addr, with a fixup entry on the access.
 * Loads sentinels into callee-saved registers first and returns them afterwards, so a handler
 * that clobbers any register is detected. */
static void probe_access(uint64_t addr, int write, struct probe *p)
{
	uint64_t ok, rb, r12, r13, r14, r15, sp0, sp1;

	if (!write) {
		__asm__ volatile(
			"mov %%rsp, %[sp0]\n\t"
			"mov %[s_rbx], %%rbx\n\t"
			"mov %[s_r12], %%r12\n\t"
			"mov %[s_r13], %%r13\n\t"
			"mov %[s_r14], %%r14\n\t"
			"mov %[s_r15], %%r15\n\t"
			"xor %[ok], %[ok]\n\t"
			"1: movb (%[a]), %%al\n\t"
			"mov $1, %[ok]\n\t"
			"2:\n\t"
			AX_FIXUP_ENTRY("1b", "2b")
			"mov %%rbx, %[orb]\n\t"
			"mov %%r12, %[o12]\n\t"
			"mov %%r13, %[o13]\n\t"
			"mov %%r14, %[o14]\n\t"
			"mov %%r15, %[o15]\n\t"
			"mov %%rsp, %[sp1]\n\t"
			: [ok] "=&r"(ok), [orb] "=m"(rb), [o12] "=m"(r12), [o13] "=m"(r13),
			  [o14] "=m"(r14), [o15] "=m"(r15), [sp0] "=m"(sp0), [sp1] "=m"(sp1)
			: [a] "r"(addr), [s_rbx] "i"(S_RBX & 0x7FFFFFFF), [s_r12] "i"(S_R12 & 0x7FFFFFFF),
			  [s_r13] "i"(S_R13 & 0x7FFFFFFF), [s_r14] "i"(S_R14 & 0x7FFFFFFF),
			  [s_r15] "i"(S_R15 & 0x7FFFFFFF)
			: "rax", "rbx", "r12", "r13", "r14", "r15", "memory", "cc");
	} else {
		__asm__ volatile(
			"mov %%rsp, %[sp0]\n\t"
			"mov %[s_rbx], %%rbx\n\t"
			"mov %[s_r12], %%r12\n\t"
			"mov %[s_r13], %%r13\n\t"
			"mov %[s_r14], %%r14\n\t"
			"mov %[s_r15], %%r15\n\t"
			"xor %[ok], %[ok]\n\t"
			"1: movb $0x5A, (%[a])\n\t"
			"mov $1, %[ok]\n\t"
			"2:\n\t"
			AX_FIXUP_ENTRY("1b", "2b")
			"mov %%rbx, %[orb]\n\t"
			"mov %%r12, %[o12]\n\t"
			"mov %%r13, %[o13]\n\t"
			"mov %%r14, %[o14]\n\t"
			"mov %%r15, %[o15]\n\t"
			"mov %%rsp, %[sp1]\n\t"
			: [ok] "=&r"(ok), [orb] "=m"(rb), [o12] "=m"(r12), [o13] "=m"(r13),
			  [o14] "=m"(r14), [o15] "=m"(r15), [sp0] "=m"(sp0), [sp1] "=m"(sp1)
			: [a] "r"(addr), [s_rbx] "i"(S_RBX & 0x7FFFFFFF), [s_r12] "i"(S_R12 & 0x7FFFFFFF),
			  [s_r13] "i"(S_R13 & 0x7FFFFFFF), [s_r14] "i"(S_R14 & 0x7FFFFFFF),
			  [s_r15] "i"(S_R15 & 0x7FFFFFFF)
			: "rax", "rbx", "r12", "r13", "r14", "r15", "memory", "cc");
	}
	p->ok = ok; p->rbx = rb; p->r12 = r12; p->r13 = r13; p->r14 = r14; p->r15 = r15;
	p->rsp_before = sp0; p->rsp_after = sp1;
}

static int regs_intact(const struct probe *p)
{
	/* sentinels are the sign-extended 32-bit immediates (mov $imm32, %r64 sign-extends) */
	return p->rbx == (S_RBX & 0x7FFFFFFF) && p->r12 == (S_R12 & 0x7FFFFFFF) &&
	       p->r13 == (S_R13 & 0x7FFFFFFF) && p->r14 == (S_R14 & 0x7FFFFFFF) &&
	       p->r15 == (S_R15 & 0x7FFFFFFF) && p->rsp_before == p->rsp_after;
}

unsigned axv_test_pf(void)
{
	struct axv_suite s;
	struct probe p;
	axv_begin(&s, "arch_x86_64_pf");

	axv_check(&s, "fixup_lookup_unknown_rip_is_zero", ax_fixup_lookup(0) == 0);	/* lookup of a bogus rip is 0, not a crash */

	/* 1. read fault, handler declines, fixup resumes; registers intact */
	h_calls = 0; h_map_as = 0; h_ret = 1;
	axv_check(&s, "register_handler_ok", ax_pf_register_handler(handler) == 0);
	axv_check(&s, "register_second_busy", ax_pf_register_handler(handler) == -EBUSY);
	probe_access(TARGET, 0, &p);
	axv_check(&s, "fixup_read_resumes", p.ok == 0);
	axv_check(&s, "fixup_leaves_registers_intact", regs_intact(&p));
	axv_check(&s, "handler_runs_before_fixup", h_calls == 1);
	axv_check(&s, "handler_gets_cr2", h_addr == TARGET);
	axv_check(&s, "err_read_notpresent_kernel", (h_err & (AX_PF_PRESENT | AX_PF_WRITE | AX_PF_USER)) == 0);

	/* 2. write fault: error code has the W bit */
	h_calls = 0;
	probe_access(TARGET + 8, 1, &p);
	axv_check(&s, "fixup_write_resumes", p.ok == 0 && regs_intact(&p));
	axv_check(&s, "err_write_bit", h_calls == 1 && (h_err & AX_PF_WRITE) && !(h_err & AX_PF_PRESENT));

	/* 3. handler resolves (demand paging): the access is retried and succeeds */
	struct ax_aspace *as = ax_aspace_new();
	if (as) {
		struct ax_aspace *k = ax_aspace_kernel();
		h_calls = 0; h_map_as = as; h_ret = 0;
		ax_aspace_switch(as);
		probe_access(TARGET + 16, 1, &p);
		uint8_t v = *(volatile uint8_t *)(TARGET + 16);
		ax_aspace_switch(k);
		h_map_as = 0;
		axv_check(&s, "handler_resolves_access_retried", p.ok == 1 && h_calls == 1 && v == 0x5A);
		axv_check(&s, "handler_resolve_keeps_registers", regs_intact(&p));
		ax_aspace_destroy(as);
	} else {
		axv_fail(&s, "handler_resolves_access_retried");
		axv_fail(&s, "handler_resolve_keeps_registers");
	}

	/* 4. unregister: afterwards the fixup path alone still works, handler not called */
	axv_check(&s, "unregister_ok", ax_pf_register_handler((ax_pf_handler_fn)0) == 0);
	h_calls = 0;
	probe_access(TARGET + 32, 0, &p);
	axv_check(&s, "fixup_works_without_handler", p.ok == 0 && regs_intact(&p) && h_calls == 0);
	axv_check(&s, "register_again_after_unregister", ax_pf_register_handler(handler) == 0);
	ax_pf_register_handler((ax_pf_handler_fn)0);

	/* 5. cases that must panic by design */
	axv_skip(&s, "kernel_address_fault_panics");
	axv_skip(&s, "user_address_without_fixup_panics");

	axv_end(&s);
	return s.fail;
}
#endif
