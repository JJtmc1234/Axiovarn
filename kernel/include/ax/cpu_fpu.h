/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/cpu_fpu.h - enable x87/SSE for user mode (T008 follow-up, owner L04-W05).
 * The kernel itself is built -mno-sse and never uses XMM; this only makes SSE legal for ring 3
 * (musl's memset uses movd/pxor). Context switch FXSAVE/FXRSTOR is the scheduler's job (W08/W12).
 * UNVERIFIED until run in QEMU.
 *
 * Call ax_cpu_fpu_init() on the BSP and on EVERY AP, as early as possible, before any ring-3
 * entry. It needs no memory manager, no interrupts and no ACPI, so it must not depend on
 * AX_ARCH_ENABLE_INTERRUPTS: W14 calls it in arch_init right after ax_exceptions_init(), and the
 * AP entry path calls it as well. OSXSAVE/AVX are NOT enabled.
 */
#ifndef AX_CPU_FPU_H
#define AX_CPU_FPU_H

#include <stdbool.h>
#include <stdint.h>

#define AX_CR0_MP        (1ull << 1)
#define AX_CR0_EM        (1ull << 2)
#define AX_CR0_TS        (1ull << 3)
#define AX_CR0_NE        (1ull << 5)
#define AX_CR4_OSFXSR    (1ull << 9)
#define AX_CR4_OSXMMEXCPT (1ull << 10)
#define AX_CR4_OSXSAVE   (1ull << 18)
#define AX_MXCSR_DEFAULT 0x1F80u   /* all SIMD exceptions masked, round to nearest */

/* CPUID.1:EDX bits. */
#define AX_CPUID1_EDX_FPU   (1u << 0)
#define AX_CPUID1_EDX_FXSR  (1u << 24)
#define AX_CPUID1_EDX_SSE   (1u << 25)
#define AX_CPUID1_EDX_SSE2  (1u << 26)

/* Pure helpers (host-testable): the register values ax_cpu_fpu_init() writes. */
static inline uint64_t ax_fpu_cr0(uint64_t cr0)
{ return (cr0 & ~(AX_CR0_EM | AX_CR0_TS)) | AX_CR0_MP | AX_CR0_NE; }

static inline uint64_t ax_fpu_cr4(uint64_t cr4)
{ return cr4 | AX_CR4_OSFXSR | AX_CR4_OSXMMEXCPT; }   /* OSXSAVE left exactly as it was */

static inline bool ax_fpu_cpuid_ok(uint32_t cpuid1_edx)
{
	const uint32_t need = AX_CPUID1_EDX_FPU | AX_CPUID1_EDX_FXSR | AX_CPUID1_EDX_SSE | AX_CPUID1_EDX_SSE2;
	return (cpuid1_edx & need) == need;
}

/* Returns 0, or -1 if the CPU lacks FPU/FXSR/SSE/SSE2 (logged; no register is touched). */
int ax_cpu_fpu_init(void);

#endif
