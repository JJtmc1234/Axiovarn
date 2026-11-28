/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_fpu. UNVERIFIED (not yet run in QEMU). Owner: L04-W05.
 * Plugs into W13's ax_arch_selftest() via axv_test_fpu(); uses test_axv.h markers.
 *
 * Always (AXV_SELFTEST): read CR0/CR4/MXCSR back and assert the bits ax_cpu_fpu_init() sets.
 * Only with -DAX_FPU_SELFTEST=1 additionally: execute a real SSE instruction in ring 0 (the same
 * `movd %esi,%xmm0` that killed musl's memset) and a negative control (CR4.OSFXSR cleared => the
 * same instruction must #UD, caught with W03's exception hook; bits restored afterwards).
 * Without AX_FPU_SELFTEST those two cases report SKIP: the kernel is -mno-sse and does not
 * otherwise execute SSE, so this is opt-in. The instructions are emitted as raw bytes (the
 * compiler is told -mno-sse) and clobber xmm0, which kernel code never uses. */
#ifdef AXV_SELFTEST
#include "test_axv.h"
#include <ax/cpu_fpu.h>
#include <ax/exception.h>

static inline uint64_t t_cr0(void) { uint64_t v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v; }
static inline uint64_t t_cr4(void) { uint64_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }

#ifdef AX_FPU_SELFTEST
static inline void t_cr4_write(uint64_t v) { __asm__ volatile("mov %0, %%cr4" :: "r"(v) : "memory"); }

static volatile unsigned ud_hits;

/* movd %esi,%xmm0 is 66 0F 6E C6: 4 bytes, skipped on #UD. */
static int ud_hook(struct ax_regs *r)
{
	ud_hits++;
	r->rip += 4;
	return 1;
}

static inline void sse_probe(void)
{
	register uint32_t esi __asm__("esi") = 0x5a5a5a5a;
	__asm__ volatile(".byte 0x66, 0x0f, 0x6e, 0xc6" :: "r"(esi));   /* movd %esi, %xmm0 */
}
#endif

unsigned axv_test_fpu(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_fpu");

	uint64_t cr0 = t_cr0(), cr4 = t_cr4();
	axv_puts("fpu: cr0="); axv_putu((unsigned)cr0); axv_puts(" cr4="); axv_putu((unsigned)cr4); axv_puts("\n");

	axv_check(&s, "cr0_em_clear", !(cr0 & AX_CR0_EM));
	axv_check(&s, "cr0_mp_set", (cr0 & AX_CR0_MP) != 0);
	axv_check(&s, "cr0_ts_clear", !(cr0 & AX_CR0_TS));
	axv_check(&s, "cr0_ne_set", (cr0 & AX_CR0_NE) != 0);
	axv_check(&s, "cr4_osfxsr_set", (cr4 & AX_CR4_OSFXSR) != 0);
	axv_check(&s, "cr4_osxmmexcpt_set", (cr4 & AX_CR4_OSXMMEXCPT) != 0);
	axv_check(&s, "cr4_osxsave_untouched_clear", !(cr4 & AX_CR4_OSXSAVE));

#ifdef AX_FPU_SELFTEST
	/* stmxcsr is itself an SSE instruction: only legal now that OSFXSR is set. */
	uint32_t mxcsr = 0;
	__asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
	axv_check(&s, "mxcsr_default", mxcsr == AX_MXCSR_DEFAULT);

	ud_hits = 0;
	ax_exception_set_hook(6, ud_hook);
	sse_probe();
	axv_check(&s, "sse_instruction_executes", ud_hits == 0);

	/* Negative control: with OSFXSR cleared the same instruction must #UD. */
	t_cr4_write(cr4 & ~AX_CR4_OSFXSR);
	ud_hits = 0;
	sse_probe();
	t_cr4_write(cr4);	/* restore before anything else can run SSE */
	axv_check(&s, "negative_control_ud_without_osfxsr", ud_hits == 1);
	ax_exception_set_hook(6, (ax_exception_hook_fn)0);
	axv_check(&s, "bits_restored", t_cr4() == cr4);
#else
	axv_skip(&s, "mxcsr_default");
	axv_skip(&s, "sse_instruction_executes");
	axv_skip(&s, "negative_control_ud_without_osfxsr");
	axv_skip(&s, "bits_restored");
#endif

	axv_end(&s);
	return s.fail;
}
#endif /* AXV_SELFTEST */
