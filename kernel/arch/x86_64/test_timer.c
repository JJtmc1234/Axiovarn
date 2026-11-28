/* SPDX-License-Identifier: GPL-3.0-only */
#ifdef AXV_SELFTEST
/* Suite arch_x86_64_timer. UNVERIFIED. Owner: L04-W13. */
#include "test_axv.h"
#include <ax/time.h>
#include <ax/refclk.h>
#include <ax/printk.h>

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

	/* Wall-clock check: 100 ticks (1 s nominal) measured in TSC cycles. TSC is calibrated
	 * against the PIT, so this is independent of the LAPIC timer. Tolerance 10%. */
	{
		uint64_t hz = ax_tsc_hz(), tk = ax_timer_hz();
		uint64_t a = ax_ticks(), c1 = ax_rdtsc();
		while (ax_ticks() < a + tk && ax_rdtsc() - c1 < BOUND_CYCLES)
			;
		uint64_t dt = ax_ticks() - a, cyc = ax_rdtsc() - c1;
		/* tick rate in milli-Hz = dt * hz * 1000 / cyc */
		uint64_t mhz = cyc ? (dt * (hz / 1000) * 1000) / (cyc / 1000) : 0;
		printk("timer: %llu ticks in %llu tsc cycles (tsc %llu Hz) = %llu.%03llu Hz, nominal %llu\n",
		       (unsigned long long)dt, (unsigned long long)cyc, (unsigned long long)hz,
		       (unsigned long long)(mhz / 1000), (unsigned long long)(mhz % 1000),
		       (unsigned long long)tk);
		axv_check(&s, "tick_rate_vs_tsc_10pct", dt >= tk && hz &&
			  mhz >= tk * 1000 * 9 / 10 && mhz <= tk * 1000 * 11 / 10);
	}

	axv_end(&s);
	return s.fail;
}
#endif
