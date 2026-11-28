/* Suite arch_x86_64_timer. UNVERIFIED. Owner: L04-W13. */
#include "test_axv.h"
#include <ax/time.h>

/* Wall bound by TSC cycles so a dead timer FAILs instead of hanging. */
#define BOUND_CYCLES 8000000000ULL

unsigned axv_test_timer(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_timer");

	ax_sti();
	uint64_t t0 = ax_ticks(), n0 = ax_time_ns(), c0 = ax_rdtsc();
	while (ax_ticks() < t0 + 5 && ax_rdtsc() - c0 < BOUND_CYCLES)
		;
	uint64_t t1 = ax_ticks(), n1 = ax_time_ns();
	axv_check(&s, "ticks_advance", t1 >= t0 + 5);
	axv_check(&s, "time_ns_monotonic", n1 > n0);

	/* 5 ticks at default 100 Hz = ~50 ms; allow wide tolerance (20..500 ms). */
	uint64_t ms = (n1 - n0) / 1000000ULL;
	axv_check(&s, "tick_rate_plausible", t1 >= t0 + 5 && ms >= 20 && ms <= 500);

	axv_end(&s);
	return s.fail;
}
