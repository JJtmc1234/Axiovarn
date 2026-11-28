/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/core/random_selftest.c - in-kernel RNG selftest (T020, L16-W03).
 * Built only with -DAX_BOOT_TEST=1; the default kernel is unchanged. Output format
 * (docs/DECISIONS.md, enforced by tests/boot/random.sh):
 *   AXV-TEST BEGIN random
 *   AXV-TEST PASS|FAIL|SKIP random.<case> [reason]
 *   AXV-TEST END random pass=<n> fail=<n> skip=<n>
 * A case that cannot apply is SKIP with a reason, never a fake PASS.
 */
#ifdef AX_BOOT_TEST
#include <stddef.h>
#include <stdint.h>
#include <ax/printk.h>
#include <ax/random.h>
#include <ax/random_boot.h>

static unsigned n_pass, n_fail, n_skip;

static void pass(const char *c) { n_pass++; printk("AXV-TEST PASS random.%s\n", c); }
static void fail(const char *c, const char *why) { n_fail++; printk("AXV-TEST FAIL random.%s %s\n", c, why); }
static void skip(const char *c, const char *why) { n_skip++; printk("AXV-TEST SKIP random.%s %s\n", c, why); }

static int all_zero(const uint8_t *b, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
		if (b[i])
			return 0;
	return 1;
}

static int same(const uint8_t *a, const uint8_t *b, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return 0;
	return 1;
}

void random_selftest_run(void)
{
	uint8_t a[32], b[32];
	unsigned st = rng_seed_state();
	size_t i;

	printk("AXV-TEST BEGIN random\n");

	/* The line we printed must agree with the RNG's current state and mask. */
	if (random_boot_printed_state() == st && random_boot_printed_mask() == rng_hw_source_mask())
		pass("seed_line_consistent");
	else
		fail("seed_line_consistent", "printed state/mask differ from rng_seed_state()/rng_hw_source_mask()");

	if (st == RNG_SEEDED) {
		int ra, rb;
		for (i = 0; i < sizeof a; i++)
			a[i] = b[i] = 0;
		ra = rng_get_bytes(a, sizeof a);
		rb = rng_get_bytes(b, sizeof b);
		if (ra == 0 && rb == 0)
			pass("seeded_get_ok");
		else
			fail("seeded_get_ok", "rng_get_bytes returned nonzero in state seeded");
		if (!same(a, b, sizeof a))
			pass("seeded_buffers_differ");
		else
			fail("seeded_buffers_differ", "two 32-byte outputs are identical");
		if (!all_zero(a, sizeof a) && !all_zero(b, sizeof b))
			pass("seeded_not_all_zero");
		else
			fail("seeded_not_all_zero", "an output buffer is all zero");
		skip("unseeded_refuses", "state is seeded, refusal path not exercised in this boot");
	} else {
		int r;
		skip("seeded_get_ok", "not seeded (state<2), seeded path not exercised in this boot");
		skip("seeded_buffers_differ", "not seeded (state<2), seeded path not exercised in this boot");
		skip("seeded_not_all_zero", "not seeded (state<2), seeded path not exercised in this boot");
		for (i = 0; i < sizeof a; i++)
			a[i] = 0xA5;
		r = rng_get_bytes(a, sizeof a);
		if (r == RNG_ERR_NOTSEEDED)
			pass("unseeded_refuses");
		else
			fail("unseeded_refuses", "rng_get_bytes did not return -1 before seeding");
		for (i = 0; i < sizeof a; i++)
			if (a[i] != 0xA5)
				break;
		if (i == sizeof a)
			pass("unseeded_writes_nothing");
		else
			fail("unseeded_writes_nothing", "buffer was modified by a refused call");
	}

	printk("AXV-TEST END random pass=%u fail=%u skip=%u\n", n_pass, n_fail, n_skip);
}
#endif /* AX_BOOT_TEST */
