/* SPDX-License-Identifier: MIT */
/* Host tests of ax_clock_init / ax_refclk_ns / PIT window against a fake CPU+PIT (fake_hw.c).
 * Host-tested, not QEMU-verified. HPET sampling is not exercised here. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ax/refclk.h>
#include <ax/log.h>
#include "../nocore.h"
#include "fake_hw.h"

void ax_clock_reset_for_test(void);

static int pass, fail, warns, infos;
#define CHECK(name, cond) do { if (cond) { pass++; printf("AXV-TEST PASS refclk_clock.%s\n", name); } \
	else { fail++; printf("AXV-TEST FAIL refclk_clock.%s\n", name); fprintf(stderr, "  %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

void ax_log(int level, const char *fmt, ...)
{
	(void)fmt;
	if (level == AX_LOG_WARN) warns++;
	if (level == AX_LOG_INFO) infos++;
}
void ax_panic(const char *fmt, ...) { (void)fmt; __builtin_trap(); }

static void fresh(void) { fake_hw_reset(); ax_clock_reset_for_test(); warns = 0; infos = 0; }
static int within_pct(uint64_t v, double ref, double pct)
{
	double d = (double)v - ref;
	if (d < 0) d = -d;
	return d <= ref * pct / 100.0;
}
static void sched(int n, int rep, const int *pct)
{
	fh.njitter = n; fh.jitter_repeat = rep;
	for (int i = 0; i < n; i++) fh.jitter_pct[i] = pct[i];
}

int main(void)
{
	printf("AXV-TEST BEGIN refclk_clock\n");

	fresh();
	CHECK("pit_clean_init", ax_clock_init() == 0);
	CHECK("pit_clean_source", strcmp(ax_tsc_source(), "pit") == 0);
	CHECK("pit_clean_accuracy_0.1pct", within_pct(ax_tsc_hz(), 3.0e9, 0.1));
	CHECK("irq_saved_and_restored_balanced", fh.irq_saves > 0 && fh.irq_saves == fh.irq_restores);
	CHECK("windows_3", fh.windows == 3);

	/* (1) IF cleared during the PIT window, restored afterwards only if it was set */
	fresh(); fh.iflag = 1;
	ax_clock_init();
	CHECK("if_clear_during_poll", fh.poll_with_if == 0);
	CHECK("if_restored_when_set", fh.iflag == 1);
	fresh(); fh.iflag = 0;
	ax_clock_init();
	CHECK("if_stays_clear_when_clear", fh.iflag == 0 && fh.poll_with_if == 0);

	/* an interrupt right after OUT rises would add 5 ms of TSC cycles; with cli it cannot land */
	fresh(); fh.iflag = 1; fh.irq_stretch = 15000000;
	ax_clock_init();
	CHECK("irq_stretch_never_applied", fh.stretch_applied == 0);
	CHECK("irq_stretch_accuracy_0.1pct", within_pct(ax_tsc_hz(), 3.0e9, 0.1));

	/* (2) outlier handling */
	fresh();
	{ int s[] = { 0, 40, 0 }; sched(3, 0, s); }
	ax_clock_init();
	CHECK("one_outlier_outvoted", within_pct(ax_tsc_hz(), 3.0e9, 0.1) && fh.windows == 3);

	fresh();
	{ int s[] = { 0, 40, 80, 0, 0, 0 }; sched(6, 0, s); }
	CHECK("two_outliers_rejected_then_retry_ok", ax_clock_init() == 0 && within_pct(ax_tsc_hz(), 3.0e9, 0.1) && fh.windows == 6);

	fresh(); fh.maxleaf = 0x15; fh.l15[0] = 1; fh.l15[1] = 100; fh.l15[2] = 30000000;   /* 3.0 GHz */
	{ int s[] = { 0, 40, 80 }; sched(3, 1, s); }
	CHECK("persistent_noise_falls_to_cpuid", ax_clock_init() == 0 && strcmp(ax_tsc_source(), "cpuid15") == 0 && ax_tsc_hz() == 3000000000ull);

	fresh();
	{ int s[] = { 0, 40, 80 }; sched(3, 1, s); }
	CHECK("persistent_noise_no_cpuid_fails", ax_clock_init() == -1 && ax_tsc_hz() == 0);

	/* CPUID cross-check */
	fresh(); fh.maxleaf = 0x15; fh.l15[0] = 1; fh.l15[1] = 100; fh.l15[2] = 30000000;
	CHECK("cpuid_agrees_used", ax_clock_init() == 0 && strcmp(ax_tsc_source(), "cpuid15") == 0 && warns == 0);
	fresh(); fh.maxleaf = 0x15; fh.l15[0] = 1; fh.l15[1] = 100; fh.l15[2] = 20000000;   /* claims 2.0 GHz */
	CHECK("cpuid_mismatch_uses_measured", ax_clock_init() == 0 && strcmp(ax_tsc_source(), "pit") == 0 && warns == 1
	      && within_pct(ax_tsc_hz(), 3.0e9, 0.1));
	fresh(); fh.ext7_edx = 1u << 8;
	ax_clock_init();
	CHECK("invariant_flag", ax_tsc_invariant() == 1);

	/* (3) software fallback: no TSC frequency at all */
	fresh(); fh.pit_dead = 1;
	CHECK("dead_pit_init_fails", ax_clock_init() == -1 && ax_tsc_hz() == 0);
	{
		uint64_t a = ax_refclk_ns(), b = ax_refclk_ns(), c = ax_refclk_ns();
		CHECK("soft_ns_strictly_monotonic", a < b && b < c);
		uint64_t start = ax_refclk_ns();
		unsigned iters = 0;
		while (ax_refclk_ns() - start < 1000000ull && iters < 100000)
			iters++;
		CHECK("soft_bounded_wait_terminates", iters < 100000 && iters >= 900 && iters <= 1100);
		uint64_t t0 = ax_refclk_ns();
		ax_refclk_delay_us(5000);
		CHECK("soft_delay_advances_clock", ax_refclk_ns() - t0 >= 5000000ull);
	}
	fresh();
	CHECK("before_init_ns_advances", ax_refclk_ns() < ax_refclk_ns());

	/* synthetic time continues into real time without going backwards */
	fresh();
	uint64_t pre = 0;
	for (int i = 0; i < 50; i++) pre = ax_refclk_ns();
	ax_clock_init();
	CHECK("soft_to_real_monotonic", ax_refclk_ns() >= pre);
	{
		uint64_t n0 = ax_refclk_ns(), t0 = fh.tsc_now;
		ax_refclk_delay_us(1000);
		CHECK("tsc_delay_waits_1ms", fh.tsc_now - t0 >= 2900000ull && fh.tsc_now - t0 < 3200000ull);
		CHECK("tsc_ns_tracks_delay", within_pct(ax_refclk_ns() - n0, 1000000.0, 5.0));
	}

	/* ax_clock_init is idempotent: a second call changes nothing and the clock never rewinds */
	uint64_t good = ax_tsc_hz();
	{
		const char *src = ax_tsc_source();
		int win = fh.windows, inf = infos;
		ax_refclk_delay_us(10000);
		uint64_t n1 = ax_refclk_ns();
		CHECK("twice_second_returns_0", ax_clock_init() == 0);
		uint64_t n2 = ax_refclk_ns();
		CHECK("twice_no_new_sampling", fh.windows == win);
		CHECK("twice_one_tsc_log_line", inf == 1 && infos == 1);
		CHECK("twice_hz_and_source_unchanged", ax_tsc_hz() == good && ax_tsc_source() == src);
		CHECK("twice_ns_monotonic", n2 >= n1);
		CHECK("twice_offset_and_base_unchanged", n2 - n1 < 1000000ull);   /* a rebase drops it by ~10 ms */
	}
	/* a second call with a dead PIT still returns 0 and keeps the calibration */
	fh.pit_dead = 1;
	CHECK("reinit_after_success_keeps_calibration", ax_clock_init() == 0 && ax_tsc_hz() == good);

	/* a failed first call leaves tsc_freq 0, so a later retry still runs and succeeds */
	fresh(); fh.pit_dead = 1;
	CHECK("failed_first_returns_error", ax_clock_init() == -1 && ax_tsc_hz() == 0);
	CHECK("failed_first_clock_still_synthetic", ax_refclk_ns() < ax_refclk_ns());
	fh.pit_dead = 0;
	CHECK("retry_after_failure_succeeds", ax_clock_init() == 0 && within_pct(ax_tsc_hz(), 3.0e9, 0.1));
	CHECK("retry_logged_once", infos == 1);
	{
		uint64_t a2 = ax_refclk_ns();
		CHECK("retry_clock_monotonic", ax_refclk_ns() >= a2);
	}

	printf("AXV-TEST END refclk_clock pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}
