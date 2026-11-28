/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test for ax/mmio_limit.h (CPU-width physical range check). Owner: L04-W06.
 * Standalone: gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -I kernel/include
 * The binary clears PR_SET_DUMPABLE before main and never raises a fatal signal. */
#include <stdio.h>
#include <sys/prctl.h>
#include <ax/mmio_limit.h>

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void __attribute__((constructor)) nocore(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

int main(void)
{
	static const unsigned widths[] = { 36, 39, 48, 52 };
	for (unsigned i = 0; i < 4; i++) {
		unsigned b = widths[i];
		uint64_t lim = 1ull << b;
		CHECK(ax_mmio_eff_bits(b) == b);
		CHECK(ax_mmio_range_ok(lim - 16, 16, b));        /* phys+len == limit */
		CHECK(!ax_mmio_range_ok(lim - 16, 17, b));       /* limit + 1 */
		CHECK(!ax_mmio_range_ok(lim, 1, b));
		CHECK(!ax_mmio_range_ok(lim, 0, b));             /* empty */
		CHECK(ax_mmio_range_ok(0xFEE00000ull, 0x1000, b));
		CHECK(!ax_mmio_range_ok(~0ull - 8, 64, b));      /* wraps */
		CHECK(!ax_mmio_range_ok(1, ~0ull, b));           /* wraps */
		CHECK(ax_mmio_range_ok(0x380000000000ull, 0x4000, b) == (b >= 46));
	}
	/* The reported bug: high BAR accepted at 48 bits, rejected at 36 (old 512 GiB rule rejected both). */
	CHECK(ax_mmio_range_ok(0x380000000000ull, 0x4000, 48));
	CHECK(!ax_mmio_range_ok(0x380000000000ull, 0x4000, 36));
	CHECK(ax_mmio_range_ok(512ull << 30, 16, 48));       /* above old limit is fine now */
	/* Fallback and cap. */
	CHECK(ax_mmio_eff_bits(0) == 36);
	CHECK(ax_mmio_eff_bits(31) == 36);
	CHECK(ax_mmio_eff_bits(32) == 32);
	CHECK(ax_mmio_eff_bits(57) == 52);
	CHECK(ax_mmio_eff_bits(255) == 52);
	CHECK(!ax_mmio_range_ok(1ull << 52, 1, 255));
	CHECK(ax_mmio_range_ok((1ull << 52) - 1, 1, 255));
	CHECK(ax_mmio_range_ok(0x1000, 16, 0) && !ax_mmio_range_ok(1ull << 36, 1, 0));
	printf("mmio_limit: %d checks, %d failed\n", total, fails);
	if (!fails) printf("ALL PASS\n");
	return fails ? 1 : 0;
}
