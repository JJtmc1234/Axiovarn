/* SPDX-License-Identifier: GPL-3.0-only */
/* Per-CPU x87/SSE enable for user mode. Owner: L04-W05. See ax/cpu_fpu.h. UNVERIFIED in QEMU. */
#include <ax/cpu_fpu.h>
#include <ax/log.h>

static inline uint64_t cr0_read_(void)  { uint64_t v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v; }
static inline void cr0_write_(uint64_t v) { __asm__ volatile("mov %0, %%cr0" :: "r"(v) : "memory"); }
static inline uint64_t cr4_read_(void)  { uint64_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }
static inline void cr4_write_(uint64_t v) { __asm__ volatile("mov %0, %%cr4" :: "r"(v) : "memory"); }

int ax_cpu_fpu_init(void)
{
	uint32_t a, b, c, d;

	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
	if (!ax_fpu_cpuid_ok(d)) {
		ax_log(AX_LOG_ERR, "fpu: CPU lacks FPU/FXSR/SSE/SSE2 (cpuid.1:edx=%#x), user SSE will #UD",
		       (unsigned)d);
		return -1;
	}

	/* CR4 first (OSFXSR/OSXMMEXCPT), then CR0 (EM=0, MP=1, TS=0, NE=1), then reset the units.
	 * Not touching OSXSAVE: no AVX/XSAVE until the scheduler supports it. */
	cr4_write_(ax_fpu_cr4(cr4_read_()));
	cr0_write_(ax_fpu_cr0(cr0_read_()));

	uint32_t mxcsr = AX_MXCSR_DEFAULT;
	__asm__ volatile("fninit");
	__asm__ volatile("ldmxcsr %0" :: "m"(mxcsr));
	return 0;
}
