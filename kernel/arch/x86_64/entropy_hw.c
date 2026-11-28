/* SPDX-License-Identifier: GPL-3.0-only */
/* x86-64 hardware entropy: CPUID detection, RDSEED, RDRAND, TSC jitter, fallback.
 * See ax/entropy_hw.h for the honesty rules and credit policy. */
#include <ax/entropy_hw.h>

#ifdef AX_ENTHW_HOST_TEST
/* Host unit test: the test supplies the four hardware primitives so every path
 * (missing CPUID bits, failing RDRAND, stuck TSC, ...) can be exercised. */
void enthw_cpuid(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d);
int  enthw_rdrand64(u64 *v);  /* 1 = CF set (value valid), 0 = CF clear */
int  enthw_rdseed64(u64 *v);
u64  enthw_rdtsc(void);
#define cpuid_(l, s, a, b, c, d) enthw_cpuid(l, s, a, b, c, d)
#define rdrand_step(v)           enthw_rdrand64(v)
#define rdseed_step(v)           enthw_rdseed64(v)
#define read_tsc()               enthw_rdtsc()
static inline void cpu_relax(void) {}
#else
static inline void cpuid_(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d)
{
	__asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}
static inline int rdrand_step(u64 *v)
{
	unsigned char ok;
	__asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok) : : "cc");
	return ok;
}
static inline int rdseed_step(u64 *v)
{
	unsigned char ok;
	__asm__ volatile("rdseed %0; setc %1" : "=r"(*v), "=qm"(ok) : : "cc");
	return ok;
}
static inline u64 read_tsc(void)
{
	u32 lo, hi;
	__asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
	return ((u64)hi << 32) | lo;
}
static inline void cpu_relax(void) { __asm__ volatile("pause" : : : "memory"); }
#endif

static u64 cpuid_flags;
static bool cpuid_done;
static u64 worked_mask;
static u64 boot_counter;

u64 entropy_hw_detect(void)
{
	if (cpuid_done)
		return cpuid_flags;
	u64 f = 0;
	u32 a, b, c, d, maxleaf, maxext;
	cpuid_(0, 0, &maxleaf, &b, &c, &d);
	if (maxleaf >= 1) {
		cpuid_(1, 0, &a, &b, &c, &d);
		if (c & (1u << 30)) f |= AX_ENTHW_CPUID_RDRAND;
		if (c & (1u << 31)) f |= AX_ENTHW_HYPERVISOR;
		if (d & (1u << 4))  f |= AX_ENTHW_CPUID_TSC;
	}
	if (maxleaf >= 7) {
		cpuid_(7, 0, &a, &b, &c, &d);
		if (b & (1u << 18)) f |= AX_ENTHW_CPUID_RDSEED;
	}
	cpuid_(0x80000000u, 0, &maxext, &b, &c, &d);
	if (maxext >= 0x80000007u) {
		cpuid_(0x80000007u, 0, &a, &b, &c, &d);
		if (d & (1u << 8)) f |= AX_ENTHW_CPUID_INV_TSC;
	}
	cpuid_flags = f;
	cpuid_done = true;
	return f;
}

/* One 64-bit word from RDRAND/RDSEED with bounded retries. A CF=1 result of all-zeros or
 * all-ones is treated as a failed draw (known broken-silicon pattern). */
static bool draw64(int (*step)(u64 *), unsigned retries, u64 *out)
{
	for (unsigned i = 0; i < retries; i++) {
		u64 v;
		if (step(&v) && v != 0 && v != ~0ull) {
			*out = v;
			return true;
		}
		cpu_relax();
	}
	return false;
}

static int rdrand_fn(u64 *v) { return rdrand_step(v); }
static int rdseed_fn(u64 *v) { return rdseed_step(v); }

/* Fill buf from RDRAND/RDSEED; word-wise. Also rejects a source whose first 4 words are all
 * equal (stuck). Returns true only if every word was drawn. */
static bool fill_hw(int (*step)(u64 *), unsigned retries, u8 *buf, usize n, u64 *first4_state)
{
	u64 first = 0;
	bool stuck = true;
	usize words = (n + 7) / 8;
	if (words < 4) words = 4;          /* always draw >=4 to run the stuck check */
	for (usize w = 0; w < words; w++) {
		u64 v;
		if (!draw64(step, retries, &v))
			return false;
		if (w == 0) first = v;
		else if (w < 4 && v != first) stuck = false;
		for (usize k = 0; k < 8 && w * 8 + k < n; k++)
			buf[w * 8 + k] = (u8)(v >> (8 * k));
	}
	(void)first4_state;
	return !stuck;
}

static u64 rotl64(u64 x, unsigned r) { return (x << r) | (x >> (64 - r)); }

/* TSC jitter: time a short dependent-memory workload; the low bits of the cycle deltas carry
 * scheduling/cache/bus noise. Health test: over HEALTH_SAMPLES deltas require >= 8 distinct
 * values and not a single repeated delta in more than half the samples. Fails if the TSC is
 * constant/stepped (e.g. a coarse virtual TSC). Output is one byte per 8 deltas, folded. */
/* A dependent pointer-chase over a 128 KiB table (bigger than L1, so cache/bus timing varies)
 * sits between TSC reads. tbl[i] = (a*i + c) mod 2^15 with a%4==1, c odd: a full-period cycle. */
#define JIT_TBL_N 32768u
static u32 jit_tbl[JIT_TBL_N];
static bool jit_tbl_ready;
static volatile u64 jit_sink;
static u64 jit_delta(u64 *prev, u64 *work)
{
	u64 w = *work;
	if (!jit_tbl_ready) {
		for (u32 i = 0; i < JIT_TBL_N; i++)
			jit_tbl[i] = (1103515245u * i + 12345u) & (JIT_TBL_N - 1);
		jit_tbl_ready = true;
	}
	u32 idx = (u32)w & (JIT_TBL_N - 1);
	for (int i = 0; i < 16; i++)
		idx = jit_tbl[idx];
	w = w * 6364136223846793005ull + idx;
	jit_sink = w;
	*work = w;
	u64 t = read_tsc();
	u64 d = t - *prev;
	*prev = t;
	return d;
}

static bool jitter_fill(u8 *buf, usize n)
{
	u64 prev = read_tsc(), work = prev;
	u64 deltas[AX_ENTHW_JITTER_HEALTH_SAMPLES];
	unsigned distinct = 0, maxrep = 0;
	for (unsigned i = 0; i < AX_ENTHW_JITTER_HEALTH_SAMPLES; i++) {
		deltas[i] = jit_delta(&prev, &work);
		unsigned rep = 0;
		bool seen = false;
		for (unsigned j = 0; j < i; j++)
			if (deltas[j] == deltas[i]) seen = true;
		for (unsigned j = 0; j <= i; j++)
			if (deltas[j] == deltas[i]) rep++;
		if (!seen) distinct++;
		if (rep > maxrep) maxrep = rep;
	}
	if (distinct < 8 || maxrep > AX_ENTHW_JITTER_HEALTH_SAMPLES / 2)
		return false;
	u64 acc = 0;
	for (unsigned i = 0; i < AX_ENTHW_JITTER_HEALTH_SAMPLES; i++)
		acc = rotl64(acc, 7) ^ deltas[i];
	for (usize i = 0; i < n; i++) {
		for (int k = 0; k < 8; k++) {
			u64 d = jit_delta(&prev, &work);
			acc = rotl64(acc, 5) ^ d ^ (d << 17);
		}
		buf[i] = (u8)(acc ^ (acc >> 8) ^ (acc >> 24) ^ (acc >> 40) ^ (acc >> 56));
	}
	return true;
}

#define MAX_COLLECT 256u   /* bound per call (stack buffers); callers seed with 32..64 bytes */

usize entropy_hw_collect(void *buf, usize n, unsigned policy, struct entropy_hw_result *res)
{
	u8 *out = buf;
	u64 flags = entropy_hw_detect() & (AX_ENTHW_CPUID_RDRAND | AX_ENTHW_CPUID_RDSEED |
	                                   AX_ENTHW_CPUID_TSC | AX_ENTHW_CPUID_INV_TSC |
	                                   AX_ENTHW_HYPERVISOR);
	u32 credit_per_byte = 0;
	u8 tmp[MAX_COLLECT];
	u8 acc[MAX_COLLECT];
	bool any = false;
	bool hv = !!(flags & AX_ENTHW_HYPERVISOR);
	bool withheld = false;

	if (n == 0 || n > MAX_COLLECT || !out) {
		if (res) { res->flags = flags | AX_ENTHW_NONE_WORKED; res->credit_bits = 0; res->reserved = 0; }
		worked_mask = 0;
		return 0;
	}
	for (usize i = 0; i < n; i++) acc[i] = 0;

	/* credit(): per-source credit, withheld per policy under a hypervisor. */
#define ADD_SOURCE(okflag, failflag, call, base_credit, hv_credit_ok)                  \
	do {                                                                                 \
		if (call) {                                                                      \
			for (usize i_ = 0; i_ < n; i_++) acc[i_] ^= tmp[i_];                         \
			flags |= (okflag); any = true;                                               \
			u32 c_ = (base_credit);                                                      \
			if (hv && !(hv_credit_ok)) { c_ = 0; withheld = true; }                      \
			if (c_ > credit_per_byte) credit_per_byte = c_;                              \
		} else flags |= (failflag);                                                      \
	} while (0)
	bool trust_hv = (policy == AX_ENTHW_POLICY_TRUST_HV);

	if (flags & AX_ENTHW_CPUID_RDSEED)
		ADD_SOURCE(AX_ENTHW_OK_RDSEED, AX_ENTHW_FAIL_RDSEED,
		           fill_hw(rdseed_fn, AX_ENTHW_RDSEED_RETRIES, tmp, n, 0),
		           AX_ENTHW_CREDIT_RDSEED, trust_hv);
	if (flags & AX_ENTHW_CPUID_RDRAND)
		ADD_SOURCE(AX_ENTHW_OK_RDRAND, AX_ENTHW_FAIL_RDRAND,
		           fill_hw(rdrand_fn, AX_ENTHW_RDRAND_RETRIES, tmp, n, 0),
		           AX_ENTHW_CREDIT_RDRAND, trust_hv);
	/* TSC jitter is never credited under a hypervisor, whatever the policy. */
	if (flags & AX_ENTHW_CPUID_TSC)
		ADD_SOURCE(AX_ENTHW_OK_TSC_JITTER, AX_ENTHW_FAIL_JITTER,
		           jitter_fill(tmp, n), AX_ENTHW_CREDIT_JITTER, 0);
#undef ADD_SOURCE
	if (withheld)
		flags |= AX_ENTHW_UNTRUSTED;
	worked_mask = flags & AX_ENTHW_OK_MASK;
	for (usize i = 0; i < MAX_COLLECT; i++) tmp[i] = 0;
	if (!any) {
		flags |= AX_ENTHW_NONE_WORKED;
		if (res) { res->flags = flags; res->credit_bits = 0; res->reserved = 0; }
		for (usize i = 0; i < n; i++) acc[i] = 0;
		return 0;
	}
	for (usize i = 0; i < n; i++) { out[i] = acc[i]; acc[i] = 0; }
	if (res) { res->flags = flags; res->credit_bits = credit_per_byte * (u32)n; res->reserved = 0; }
	return n;
}

u64 entropy_hw_source_mask(void) { return worked_mask; }

void entropy_hw_fallback(void *buf, usize n)
{
	u8 *p = buf;
	u64 local = 0;
	u64 s = (u64)(uintptr)&local ^ (u64)(uintptr)&entropy_hw_fallback ^ ++boot_counter;
	if (entropy_hw_detect() & AX_ENTHW_CPUID_TSC)
		s ^= rotl64(read_tsc(), 13);
	for (usize i = 0; i < n; i++) {
		s = s * 6364136223846793005ull + 1442695040888963407ull;
		p[i] = (u8)(s >> 56);
	}
}

#ifdef AX_ENTHW_PROBE
/* Evidence probe, compiled only with -DAX_ENTHW_PROBE=1 (tests/boot/entropy_hw/run.sh hooks it
 * into a scratch copy of kmain). Prints one machine-readable line per run; never credits or
 * prints the random bytes themselves. */
#include <ax/printk.h>
void entropy_hw_probe(void)
{
	struct entropy_hw_result r;
	u8 b[32];
	usize n = entropy_hw_collect(b, sizeof b, AX_ENTHW_POLICY_DEFAULT, &r);
	u32 distinct = 0;
	for (unsigned i = 0; i < sizeof b; i++) {
		bool seen = false;
		for (unsigned j = 0; j < i; j++) if (b[j] == b[i]) seen = true;
		if (!seen) distinct++;
	}
	printk("ENTHW cpuid: rdrand=%d rdseed=%d tsc=%d inv_tsc=%d hypervisor=%d\n",
	       !!(r.flags & AX_ENTHW_CPUID_RDRAND), !!(r.flags & AX_ENTHW_CPUID_RDSEED),
	       !!(r.flags & AX_ENTHW_CPUID_TSC), !!(r.flags & AX_ENTHW_CPUID_INV_TSC),
	       !!(r.flags & AX_ENTHW_HYPERVISOR));
	printk("ENTHW worked: rdrand=%d rdseed=%d tsc_jitter=%d | failed: rdrand=%d rdseed=%d jitter=%d\n",
	       !!(r.flags & AX_ENTHW_OK_RDRAND), !!(r.flags & AX_ENTHW_OK_RDSEED),
	       !!(r.flags & AX_ENTHW_OK_TSC_JITTER), !!(r.flags & AX_ENTHW_FAIL_RDRAND),
	       !!(r.flags & AX_ENTHW_FAIL_RDSEED), !!(r.flags & AX_ENTHW_FAIL_JITTER));
	printk("ENTHW result: returned=%zu credit_bits=%u untrusted=%d none_worked=%d distinct_bytes=%u/32 mask=%llx\n",
	       n, r.credit_bits, !!(r.flags & AX_ENTHW_UNTRUSTED), !!(r.flags & AX_ENTHW_NONE_WORKED),
	       distinct, (unsigned long long)entropy_hw_source_mask());
}
#endif
