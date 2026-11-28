/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/entropy_hw.h - x86-64 hardware entropy sources (T020, L16-W01).
 *
 * Sources: RDSEED, RDRAND (each with CPUID detection and bounded retries) and a TSC jitter
 * collector. Nothing here is a CSPRNG; the pool/CSPRNG is kernel/core/random.c (L16-W02).
 * This file only gathers raw bytes and says, in flags, what actually worked.
 *
 * HONESTY RULES
 *  - A source flag in AX_ENTHW_OK_* is set only if the source produced data AND passed its
 *    health check in THIS call. CPUID saying "present" is reported separately (AX_ENTHW_CPUID_*).
 *  - Credited bits are a conservative policy number, not a measurement. See AX_ENTHW_CREDIT_*.
 *  - Under a hypervisor (CPUID.1:ECX[31]) no source can be verified by the guest. RDRAND and
 *    RDSEED return whatever the host/emulator gives (KVM: the host CPU's; TCG qemu64: not
 *    offered, CPUID says so). The TSC is virtual, and under TCG it is derived from a host clock.
 *
 * POLICY (decided by L16, compile-time AX_ENTHW_POLICY_DEFAULT, default TRUST_HV):
 *  - TRUST_HV (default): like Linux's trust-CPU default. RDRAND/RDSEED are credited when CPUID
 *    says present and the health checks pass, EVEN under a hypervisor, because otherwise the RNG
 *    would stay "weak" in every QEMU/KVM test and getrandom/AT_RANDOM would fail. We trust the
 *    host CPU's RDRAND under KVM and cannot verify it. TSC jitter is still credited 0 under a
 *    hypervisor (under TCG it comes from the host clock).
 *  - What the credit means, in plain words: RDSEED output is credited at 8 bits per byte and
 *    RDRAND at 4 bits per byte. Crediting RDSEED at 8 assumes the CPU (or, under KVM, the host
 *    CPU) delivers FULL entropy, i.e. we trust the vendor hardware and the hypervisor completely.
 *    RDRAND at 4 is a deliberate haircut because it is a DRBG output, not a raw entropy source.
 *    Nothing here can verify that trust; it is a policy choice, not a measurement.
 *  - TSC jitter is NOT reliable: measured under KVM -cpu host its health test passed 9 of 12
 *    runs (about 25% failures); under TCG qemu64 12 of 12. Seeding must never depend on it, and
 *    a consumer must accept either mask (0x300 or 0x700 under KVM; bits 8 and 9 are the
 *    RDRAND/RDSEED bits). Failure is reported honestly in AX_ENTHW_FAIL_JITTER, not hidden.
 *  - STRICT (-DAX_ENTHW_POLICY_DEFAULT=AX_ENTHW_POLICY_STRICT): credit 0 for every source under a
 *    hypervisor.
 *  - Under QEMU TCG qemu64 there is no RDRAND/RDSEED, so only jitter works, with 0 credit: the
 *    state stays weak there. That is intended.
 */
#ifndef AX_ENTROPY_HW_H
#define AX_ENTROPY_HW_H

#include <ax/types.h>

/* Detected via CPUID (says nothing about whether the source works). */
#define AX_ENTHW_CPUID_RDRAND   (1ull << 0)   /* CPUID.1:ECX[30] */
#define AX_ENTHW_CPUID_RDSEED   (1ull << 1)   /* CPUID.7.0:EBX[18] */
#define AX_ENTHW_CPUID_TSC      (1ull << 2)   /* CPUID.1:EDX[4] */
#define AX_ENTHW_CPUID_INV_TSC  (1ull << 3)   /* CPUID.80000007:EDX[8] */
#define AX_ENTHW_HYPERVISOR     (1ull << 4)   /* CPUID.1:ECX[31]: running in a VM */

/* Worked in the last entropy_hw_collect() call (data produced and health check passed). */
#define AX_ENTHW_OK_RDRAND      (1ull << 8)
#define AX_ENTHW_OK_RDSEED      (1ull << 9)
#define AX_ENTHW_OK_TSC_JITTER  (1ull << 10)
#define AX_ENTHW_OK_MASK        (AX_ENTHW_OK_RDRAND | AX_ENTHW_OK_RDSEED | AX_ENTHW_OK_TSC_JITTER)

/* Tried and failed (retries exhausted, degenerate output, or jitter health check failed). */
#define AX_ENTHW_FAIL_RDRAND    (1ull << 16)
#define AX_ENTHW_FAIL_RDSEED    (1ull << 17)
#define AX_ENTHW_FAIL_JITTER    (1ull << 18)

/* Summary flags. */
#define AX_ENTHW_NONE_WORKED    (1ull << 24)  /* no hardware source worked: use the fallback */
#define AX_ENTHW_UNTRUSTED      (1ull << 25)  /* running under a hypervisor and some credit was withheld */

/* Policy values (see POLICY above). Callers pass AX_ENTHW_POLICY_DEFAULT and do not opt in
 * by hand. */
#define AX_ENTHW_POLICY_STRICT   0u
#define AX_ENTHW_POLICY_TRUST_HV 1u
#ifndef AX_ENTHW_POLICY_DEFAULT
#define AX_ENTHW_POLICY_DEFAULT  AX_ENTHW_POLICY_TRUST_HV
#endif

/* Credit in bits per output byte (8 = full). Conservative policy, tunable here only.
 * Sources are XORed into the same bytes, so credit is the MAX of the working sources, not the sum. */
#define AX_ENTHW_CREDIT_RDSEED   8u
#define AX_ENTHW_CREDIT_RDRAND   4u
#define AX_ENTHW_CREDIT_JITTER   1u

/* Retry limits. */
#define AX_ENTHW_RDRAND_RETRIES  10u
#define AX_ENTHW_RDSEED_RETRIES  128u
#define AX_ENTHW_JITTER_HEALTH_SAMPLES 64u

struct entropy_hw_result {
	u64 flags;        /* AX_ENTHW_* */
	u32 credit_bits;  /* total bits the caller may credit for the returned bytes */
	u32 reserved;
};

/* CPUID detection only (idempotent, cheap). Returns AX_ENTHW_CPUID_*|AX_ENTHW_HYPERVISOR. */
u64 entropy_hw_detect(void);

/* Fill buf with n bytes (1..256; larger returns 0) from all working sources (XORed). Returns n
 * if at least one hardware source worked, else 0 with res->flags & AX_ENTHW_NONE_WORKED and buf untouched.
 * res may be NULL. Safe to call with interrupts off, no allocation, bounded run time. */
usize entropy_hw_collect(void *buf, usize n, unsigned policy, struct entropy_hw_result *res);

/* Worked-source bits (AX_ENTHW_OK_MASK) from the most recent collect call; 0 before any call.
 * Intended backing for rng_hw_source_mask(). */
u64 entropy_hw_source_mask(void);

/* Documented fallback when NO hardware source works. Fills buf with n bytes of low-quality
 * material (TSC if present, a boot counter, stack/code addresses). It is NOT secret and is
 * to be mixed in with ZERO credit; it only avoids identical pools on identical boots.
 * The seed state must stay "weak" until some other source (Limine data, later device
 * timing) supplies real credited entropy. */
void entropy_hw_fallback(void *buf, usize n);

#endif
