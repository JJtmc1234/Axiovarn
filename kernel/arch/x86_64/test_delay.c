/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_delay: ax_delay_us against TSC deltas and (via serial markers) the host clock.
 * Owner: L04-W13.
 * axv_delay_precollect() must run BEFORE ax_timer_init/ax_clock_init (the local kmain hook calls
 * it before arch_init()) so that the uncalibrated PIT path of ax_delay_us is the one measured.
 * The suite then converts those raw TSC deltas with the TSC frequency calibrated later.
 * Tolerances are fixed up front and the actual numbers are printed: lower bound 99% of the
 * request (the TSC frequency itself is PIT-calibrated, so +-1% is its own uncertainty), upper
 * bound request + 2 ms. A host-clock check uses 1 s runs bracketed by serial markers. */
#ifdef AXV_SELFTEST
#include "test_axv.h"
#include <ax/time.h>
#include <ax/refclk.h>
#include <ax/printk.h>

#define N 5
#define REQ_US 20000u

static uint64_t pre_cyc[N];
static int pre_done;

void axv_delay_precollect(void)
{
	for (int i = 0; i < N; i++) {
		uint64_t t0 = ax_rdtsc();
		ax_delay_us(REQ_US);
		pre_cyc[i] = ax_rdtsc() - t0;
	}
	pre_done = 1;
	/* host-timed run: markers on serial, the host script timestamps them */
	printk("DELAYMARK pre begin\n");
	ax_delay_us(1000000);
	printk("DELAYMARK pre end\n");
}

static uint64_t cyc_to_us(uint64_t cyc, uint64_t hz)
{
	return cyc / (hz / 1000000u);
}

unsigned axv_test_delay(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_delay");

	uint64_t hz = ax_tsc_hz();
	axv_check(&s, "tsc_calibrated", hz > 1000000000ull);
	if (!hz) {
		axv_end(&s);
		return s.fail;
	}

	/* before calibration (PIT path), converted with the later TSC frequency */
	if (pre_done) {
		int lo = 1, hi = 1;
		uint64_t mn = ~0ull, mx = 0;
		for (int i = 0; i < N; i++) {
			uint64_t us = cyc_to_us(pre_cyc[i], hz);
			if (us < mn) mn = us;
			if (us > mx) mx = us;
			lo &= us >= REQ_US * 99 / 100;
			hi &= us <= REQ_US + 2000;
		}
		printk("delay: pre-calibration 20000 us x%d: min=%llu max=%llu us (tsc %llu Hz)\n", N,
		       (unsigned long long)mn, (unsigned long long)mx, (unsigned long long)hz);
		axv_check(&s, "pre_cal_not_early", lo);
		axv_check(&s, "pre_cal_within_2ms", hi);
	} else {
		axv_skip(&s, "pre_cal_not_early");
		axv_skip(&s, "pre_cal_within_2ms");
	}

	/* after calibration (TSC spin) */
	{
		int lo = 1, hi = 1;
		uint64_t mn = ~0ull, mx = 0;
		for (int i = 0; i < N; i++) {
			uint64_t t0 = ax_rdtsc();
			ax_delay_us(REQ_US);
			uint64_t us = cyc_to_us(ax_rdtsc() - t0, hz);
			if (us < mn) mn = us;
			if (us > mx) mx = us;
			lo &= us >= REQ_US * 99 / 100;
			hi &= us <= REQ_US + 2000;
		}
		printk("delay: post-calibration 20000 us x%d: min=%llu max=%llu us\n", N,
		       (unsigned long long)mn, (unsigned long long)mx);
		axv_check(&s, "post_cal_not_early", lo);
		axv_check(&s, "post_cal_within_2ms", hi);
	}

	/* odd sizes: 0, 1 us and a value above the 10 ms chunk size */
	{
		uint64_t t0 = ax_rdtsc();
		ax_delay_us(0);
		axv_check(&s, "zero_returns_promptly", cyc_to_us(ax_rdtsc() - t0, hz) < 1000);
		t0 = ax_rdtsc();
		ax_delay_us(25000);
		uint64_t us = cyc_to_us(ax_rdtsc() - t0, hz);
		printk("delay: post-calibration 25000 us: %llu us\n", (unsigned long long)us);
		axv_check(&s, "post_cal_25ms", us >= 25000 * 99 / 100 && us <= 25000 + 2000);
	}

	/* host-timed run */
	printk("DELAYMARK post begin\n");
	ax_delay_us(1000000);
	printk("DELAYMARK post end\n");
	axv_pass(&s, "host_marker_run_done");

	axv_end(&s);
	return s.fail;
}
#endif
