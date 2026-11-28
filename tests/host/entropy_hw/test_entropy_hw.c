/* SPDX-License-Identifier: MIT */
/* Host test for kernel/arch/x86_64/entropy_hw.c with mocked CPUID/RDRAND/RDSEED/TSC.
 * Evidence class: HOST-TESTED (mocks), not real hardware. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <ax/entropy_hw.h>

static struct {
	u32 l1c, l1d, l7b, e7d, maxleaf, maxext;
	int rdrand_mode, rdseed_mode, tsc_mode;
	u64 ctr, lcg;
} M;
enum { OK, FAIL_CF, ZEROS, ALLONES, CONST_, };   /* draw modes */
enum { TSC_NOISY, TSC_CONST, TSC_STEP };

void enthw_cpuid(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d)
{
	*a = *b = *c = *d = 0;
	if (leaf == 0) *a = M.maxleaf;
	else if (leaf == 1) { *c = M.l1c; *d = M.l1d; }
	else if (leaf == 7 && sub == 0) *b = M.l7b;
	else if (leaf == 0x80000000u) *a = M.maxext;
	else if (leaf == 0x80000007u) *d = M.e7d;
}
static u64 rnd(void) { M.lcg = M.lcg * 6364136223846793005ull + 1442695040888963407ull; return M.lcg ^ (M.lcg >> 31); }
static int draw(int mode, u64 *v)
{
	switch (mode) {
	case OK: *v = rnd() | 1; return 1;
	case FAIL_CF: *v = 0; return 0;
	case ZEROS: *v = 0; return 1;
	case ALLONES: *v = ~0ull; return 1;
	default: *v = 0x1234567890abcdefull; return 1;
	}
}
int enthw_rdrand64(u64 *v) { return draw(M.rdrand_mode, v); }
int enthw_rdseed64(u64 *v) { return draw(M.rdseed_mode, v); }
u64 enthw_rdtsc(void)
{
	switch (M.tsc_mode) {
	case TSC_CONST: return 1000;
	case TSC_STEP:  M.ctr += 100; return M.ctr;     /* constant delta */
	default:        M.ctr += 50 + (rnd() % 97); return M.ctr;
	}
}

/* Re-include the implementation fresh each scenario by resetting its cached state. */
#include "../../../kernel/arch/x86_64/entropy_hw.c"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void reset(u32 l1c, u32 l7b, int rr, int rs, int tsc, int hv)
{
	memset(&M, 0, sizeof M);
	M.maxleaf = 7; M.maxext = 0x80000007u;
	M.l1c = l1c | (hv ? 1u << 31 : 0); M.l1d = 1u << 4; M.l7b = l7b;
	M.rdrand_mode = rr; M.rdseed_mode = rs; M.tsc_mode = tsc; M.lcg = 99;
	cpuid_done = false; worked_mask = 0;
}
#define RR (1u << 30)
#define RS (1u << 18)

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* no core dump / desktop crash popup if a bug kills us */
	u8 b[32]; struct entropy_hw_result r; usize n;

	/* all sources work, bare metal */
	reset(RR, RS, OK, OK, TSC_NOISY, 0);
	memset(b, 0, sizeof b);
	n = entropy_hw_collect(b, 32, AX_ENTHW_POLICY_STRICT, &r);
	CHECK(n == 32);
	CHECK((r.flags & AX_ENTHW_OK_MASK) == AX_ENTHW_OK_MASK);
	CHECK(r.credit_bits == 32 * 8);
	CHECK(entropy_hw_source_mask() == AX_ENTHW_OK_MASK);
	CHECK(!(r.flags & (AX_ENTHW_NONE_WORKED | AX_ENTHW_UNTRUSTED)));
	{ u8 z[32] = {0}; CHECK(memcmp(b, z, 32) != 0); }

	/* hypervisor + STRICT: works but zero credit, flagged untrusted */
	reset(RR, RS, OK, OK, TSC_NOISY, 1);
	n = entropy_hw_collect(b, 32, AX_ENTHW_POLICY_STRICT, &r);
	CHECK(n == 32 && r.credit_bits == 0);
	CHECK((r.flags & AX_ENTHW_HYPERVISOR) && (r.flags & AX_ENTHW_UNTRUSTED));
	CHECK(entropy_hw_source_mask() != 0);
	/* hypervisor + TRUST_HV: credited */
	reset(RR, RS, OK, OK, TSC_NOISY, 1);
	n = entropy_hw_collect(b, 32, AX_ENTHW_POLICY_TRUST_HV, &r);
	CHECK(n == 32 && r.credit_bits == 32 * 8);
	CHECK(r.flags & AX_ENTHW_UNTRUSTED);    /* jitter credit withheld under a hypervisor */
	/* default policy is TRUST_HV */
	CHECK(AX_ENTHW_POLICY_DEFAULT == AX_ENTHW_POLICY_TRUST_HV);
	reset(RR, RS, OK, OK, TSC_NOISY, 1);
	entropy_hw_collect(b, 32, AX_ENTHW_POLICY_DEFAULT, &r);
	CHECK(r.credit_bits == 32 * 8);
	/* hypervisor, TRUST_HV, RDRAND only: 4 bits/byte */
	reset(RR, 0, OK, OK, TSC_CONST, 1);
	n = entropy_hw_collect(b, 16, AX_ENTHW_POLICY_TRUST_HV, &r);
	CHECK(n == 16 && r.credit_bits == 16 * 4);
	/* hypervisor, TRUST_HV, jitter only (TCG-like): works, credit 0 */
	reset(0, 0, OK, OK, TSC_NOISY, 1);
	n = entropy_hw_collect(b, 16, AX_ENTHW_POLICY_TRUST_HV, &r);
	CHECK(n == 16 && (r.flags & AX_ENTHW_OK_TSC_JITTER) && r.credit_bits == 0);

	/* no RDSEED in CPUID: not tried, not reported failed; RDRAND credit is 4/byte */
	reset(RR, 0, OK, OK, TSC_NOISY, 0);
	n = entropy_hw_collect(b, 16, 0, &r);
	CHECK(n == 16 && !(r.flags & (AX_ENTHW_OK_RDSEED | AX_ENTHW_FAIL_RDSEED)));
	CHECK((r.flags & AX_ENTHW_OK_RDRAND) && r.credit_bits == 16 * 4);

	/* RDRAND CPUID present but CF never set: FAIL flag, others still work */
	reset(RR, RS, FAIL_CF, OK, TSC_NOISY, 0);
	n = entropy_hw_collect(b, 32, 0, &r);
	CHECK(n == 32 && (r.flags & AX_ENTHW_FAIL_RDRAND) && !(r.flags & AX_ENTHW_OK_RDRAND));
	CHECK(r.flags & AX_ENTHW_OK_RDSEED);

	/* degenerate outputs rejected (all-zero, all-ones, constant) */
	int bad[] = { ZEROS, ALLONES, CONST_ };
	for (unsigned i = 0; i < 3; i++) {
		reset(RR, 0, bad[i], OK, TSC_CONST, 0);
		n = entropy_hw_collect(b, 32, 0, &r);
		CHECK(n == 0 && (r.flags & AX_ENTHW_FAIL_RDRAND) && (r.flags & AX_ENTHW_NONE_WORKED));
	}

	/* nothing in CPUID at all (old CPU / TCG without the bits): none worked, buf untouched */
	reset(0, 0, OK, OK, TSC_NOISY, 0);
	M.l1d = 0;
	memset(b, 0xAA, sizeof b);
	n = entropy_hw_collect(b, 32, 0, &r);
	CHECK(n == 0 && (r.flags & AX_ENTHW_NONE_WORKED) && r.credit_bits == 0);
	CHECK(b[0] == 0xAA && b[31] == 0xAA && entropy_hw_source_mask() == 0);

	/* TSC present but constant or fixed-step: jitter health test must fail */
	reset(0, 0, OK, OK, TSC_CONST, 0);
	n = entropy_hw_collect(b, 16, 0, &r);
	CHECK(n == 0 && (r.flags & AX_ENTHW_FAIL_JITTER));
	reset(0, 0, OK, OK, TSC_STEP, 0);
	n = entropy_hw_collect(b, 16, 0, &r);
	CHECK(n == 0 && (r.flags & AX_ENTHW_FAIL_JITTER));

	/* jitter only: credited 1 bit/byte */
	reset(0, 0, OK, OK, TSC_NOISY, 0);
	n = entropy_hw_collect(b, 16, 0, &r);
	CHECK(n == 16 && r.flags & AX_ENTHW_OK_TSC_JITTER && r.credit_bits == 16);

	/* bad arguments */
	reset(RR, RS, OK, OK, TSC_NOISY, 0);
	CHECK(entropy_hw_collect(b, 0, 0, &r) == 0 && (r.flags & AX_ENTHW_NONE_WORKED));
	CHECK(entropy_hw_collect(b, 100000, 0, &r) == 0);
	CHECK(entropy_hw_collect(b, 8, 0, NULL) == 8);          /* res may be NULL */

	/* fallback: deterministic-free (differs between calls), never credited by contract */
	{ u8 f1[16], f2[16]; entropy_hw_fallback(f1, 16); entropy_hw_fallback(f2, 16);
	  CHECK(memcmp(f1, f2, 16) != 0); }

	printf("entropy_hw host test (mocked hardware): %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
