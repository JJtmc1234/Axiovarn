/* SPDX-License-Identifier: MIT */
/* Host test: shared user-pointer range predicate (<ax/user_range.h>), with the old predicate as a control. */
#include <stdio.h>
#include <stdint.h>
#include <ax/user_range.h>
#define OLD_TOP 0x0000800000000000ULL
static int old_ok(uint64_t p, uint64_t len) { return p <= OLD_TOP && len <= OLD_TOP - p; }
static int fails, old_wrong;
static void check(const char *name, int want, uint64_t p, uint64_t len)
{
	int g = !!ax_user_range_valid(p, len), o = !!old_ok(p, len), ok = g == want;
	printf("AXV-TEST %s host-user-range.%s (new=%d want=%d old=%d)\n", ok ? "PASS" : "FAIL", name, g, want, o);
	if (!ok) fails++;
	if (o != want) old_wrong++;
}
#define NEW(name, want, p, len) check(name, want, p, len)
int main(void)
{
	printf("AXV-TEST BEGIN host-user-range\n");
	NEW("ptr0_len8", 0, 0, 8);
	NEW("ptr8_len8", 0, 8, 8);
	NEW("ptr_0xFFFF_len1", 0, 0xFFFF, 1);
	NEW("below_min_spanning_min", 0, 0xFFF8, 16);
	NEW("min_len1", 1, 0x10000, 1);
	NEW("normal", 1, 0x400000, 4096);
	NEW("max_minus1_len1", 1, AX_USER_RANGE_MAX - 1, 1);
	NEW("ends_exactly_at_max", 1, AX_USER_RANGE_MAX - 4096, 4096);
	NEW("spans_max", 0, AX_USER_RANGE_MAX - 1, 2);
	NEW("at_max_len1", 0, AX_USER_RANGE_MAX, 1);
	NEW("guard_page_len1", 0, AX_USER_RANGE_MAX + 0x800, 1);
	NEW("wrap_len_huge", 0, 0x10000, ~0ULL);
	NEW("wrap_high_p", 0, 0xFFFFFFFFFFFFF000ULL, 0x2000);
	NEW("kernel_half", 0, 0xFFFF800000000000ULL, 1);
	NEW("noncanonical_hole", 0, 0x0000800000000000ULL, 1);
	NEW("len0_null", 1, 0, 0);
	NEW("len0_low", 1, 8, 0);
	NEW("len0_at_max", 1, AX_USER_RANGE_MAX, 0);
	NEW("len0_at_top", 1, AX_USER_RANGE_TOP, 0);
	NEW("len0_above_top", 0, AX_USER_RANGE_TOP + 1, 0);
	NEW("len0_kernel", 0, 0xFFFF800000000000ULL, 0);
	printf("(old predicate gave the wrong answer on %d cases)\n", old_wrong);
	printf("AXV-TEST END host-user-range fail=%d\n", fails);
	return fails != 0 || old_wrong == 0;
}
