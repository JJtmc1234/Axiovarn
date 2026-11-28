/* SPDX-License-Identifier: MIT */
/* Host test: fixup table lookup and user range check (HOST, not QEMU). */
#include <stdio.h>
#include <sys/prctl.h>
#include <ax/fixup.h>
#include <ax/arch_user.h>
static int fails;
#define CHECK(name, cond) do { int ok = !!(cond); printf("AXV-TEST %s host-fixup.%s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; } while (0)
/* host tests never leave core dumps: set in an early constructor (before main, after the sanitizer runtime init), because a crash between
 * sanitizer init and main would otherwise still dump. Verified with `coredumpctl list --since -1min`. */
static void __attribute__((constructor(101))) no_core_dump(void) { prctl(PR_SET_DUMPABLE, 0); }

int main(void)
{
	printf("AXV-TEST BEGIN host-fixup\n");
	const struct ax_fixup t[] = { { 0x1000, 0x1010 }, { 0x2000, 0x2008 }, { 0x3000, 0x3004 } };
	const struct ax_fixup *e = t + 3;
	CHECK("hit_first", ax_fixup_lookup_in(t, e, 0x1000) == 0x1010);
	CHECK("hit_last", ax_fixup_lookup_in(t, e, 0x3000) == 0x3004);
	CHECK("miss", ax_fixup_lookup_in(t, e, 0x2001) == 0);
	CHECK("empty", ax_fixup_lookup_in(t, t, 0x1000) == 0);
	CHECK("range_ok_small", ax_arch_user_range_ok(0x400000, 4096));
	CHECK("range_zero_len_at_top", ax_arch_user_range_ok(0x0000800000000000ULL, 0));
	CHECK("range_crosses_top", !ax_arch_user_range_ok(0x00007ffffffff000ULL, 8192));
	CHECK("range_kernel_addr", !ax_arch_user_range_ok(0xffff800000000000ULL, 1));
	CHECK("range_wrap", !ax_arch_user_range_ok(0x1000, ~0ULL));
	printf("AXV-TEST END host-fixup fail=%d\n", fails);
	return fails != 0;
}
