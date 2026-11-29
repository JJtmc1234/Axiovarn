/* SPDX-License-Identifier: GPL-3.0-only */
/* TSC frequency, ax_clock_init and the TSC-based clock/delay (L04-W09). */
#include <ax/refclk.h>
#include <ax/log.h>
#include "refclk_hw.h"

#define SAMPLES      3
#define SAMPLE_MS    20u
#define AGREE_PCT    5u        /* CPUID value is trusted if within 5% of the measured one */
#ifndef AX_HPET_SPIN_LIMIT
#define AX_HPET_SPIN_LIMIT 400000000ull
#endif
#define SOFT_STEP_NS 1000u     /* synthetic time per ax_refclk_ns() call when no TSC exists */

static uint64_t tsc_freq;
static uint64_t tsc_base;
static const char *tsc_src = "none";
static int tsc_inv;
/* Synthetic clock for when no TSC frequency is known (before ax_clock_init or after a failed one):
 * each ax_refclk_ns() call advances it by SOFT_STEP_NS, each delay by its length. It is NOT real
 * time, only guarantees that bounded waits built on ax_refclk_ns() terminate. Updated with relaxed
 * atomic adds, so concurrent callers on several CPUs never lose a step (each add is one atomic
 * RMW; only the total matters, no ordering against other memory is needed). When the TSC is
 * calibrated, real time continues from the synthetic value. */
static uint64_t soft_ns;
static uint64_t ns_offset;

uint64_t ax_tsc_hz(void) { return __atomic_load_n(&tsc_freq, __ATOMIC_ACQUIRE); }
int ax_tsc_invariant(void) { return tsc_inv; }
uint64_t ax_tsc_read(void) { return rc_rdtsc(); }
const char *ax_tsc_source(void) { return tsc_src; }

/* One TSC-cycles-per-reference measurement window. Returns Hz or 0. */
static uint64_t sample_once(int use_hpet)
{
	uint64_t delta;
	if (use_hpet) {
		unsigned long irq = rc_irq_save();   /* same reason as the PIT window: no stretched sample */
		uint64_t hz = ax_hpet_hz();
		uint64_t want = hz * SAMPLE_MS / 1000u;
		uint64_t h0 = ax_hpet_read();
		uint64_t t0 = rc_rdtsc();
		uint64_t spins = 0, h1;
		do {
			h1 = ax_hpet_read();
			if (++spins > AX_HPET_SPIN_LIMIT) {
				rc_irq_restore(irq);
				return 0;
			}
		} while (((h1 - h0) & 0xFFFFFFFFull) < want);   /* works for 32 bit wrap too */
		uint64_t t1 = rc_rdtsc();
		rc_irq_restore(irq);
		return ax_tsc_hz_from_ticks(t1 - t0, (h1 - h0) & 0xFFFFFFFFull, hz);
	}
	uint32_t ticks = (uint32_t)((uint64_t)AX_PIT_HZ * SAMPLE_MS / 1000u);
	if (ax_pit_measure(ticks, &delta))
		return 0;
	return ax_tsc_hz_from_ticks(delta, ticks, AX_PIT_HZ);
}

static int agrees(uint64_t a, uint64_t b);

/* Median of SAMPLES measurements. A single outlier (SMI, VM exit storm) is outvoted. If fewer
 * than two samples lie within AGREE_PCT of the median the environment is too noisy to trust
 * any of them: return 0 so the caller falls to the next source. */
static uint64_t measure_set(int use_hpet)
{
	uint64_t s[SAMPLES];
	for (int i = 0; i < SAMPLES; i++) {
		s[i] = sample_once(use_hpet);
		if (!s[i])
			return 0;
	}
	for (int i = 1; i < SAMPLES; i++)
		for (int j = i; j > 0 && s[j - 1] > s[j]; j--) {
			uint64_t t = s[j]; s[j] = s[j - 1]; s[j - 1] = t;
		}
	uint64_t med = s[SAMPLES / 2];
	int near = 0;
	for (int i = 0; i < SAMPLES; i++)
		near += agrees(s[i], med);
	return near >= 2 ? med : 0;
}

/* One retry: a rejected set is usually a one-off disturbance, and a retry costs ~60 ms. */
static uint64_t measure(int use_hpet)
{
	uint64_t hz = measure_set(use_hpet);
	return hz ? hz : measure_set(use_hpet);
}

static int agrees(uint64_t a, uint64_t b)
{
	uint64_t d = a > b ? a - b : b - a;
	return d * 100u <= b * AGREE_PCT;
}

#define COMPILER_BARRIER() __asm__ __volatile__("" ::: "memory")

/* Idempotent: once a calibration succeeded, later calls return 0 and change nothing (the clock
 * must not be rebased, or it would run backwards). tsc_freq != 0 is the "calibrated" flag, so a
 * failed first call (tsc_freq still 0) can be retried. tsc_freq is published LAST, after
 * ns_offset, tsc_base and tsc_src, so a reader that sees a nonzero tsc_freq (NMI, panic path,
 * another CPU) also sees the matching base. */
int ax_clock_init(void)
{
	if (__atomic_load_n(&tsc_freq, __ATOMIC_ACQUIRE))
		return 0;
	uint32_t a, b, c, d, maxleaf;
	rc_cpuid(0, 0, &maxleaf, &b, &c, &d);
	rc_cpuid(0x80000000u, 0, &a, &b, &c, &d);
	tsc_inv = 0;
	if (a >= 0x80000007u) {
		rc_cpuid(0x80000007u, 0, &a, &b, &c, &d);
		tsc_inv = !!(d & (1u << 8));
	}

	uint64_t cpuid_hz = 0;
	const char *cpuid_src = "none";
	if (maxleaf >= 0x15) {
		rc_cpuid(0x15, 0, &a, &b, &c, &d);
		cpuid_hz = ax_tsc_hz_from_cpuid15(a, b, c);
		if (cpuid_hz)
			cpuid_src = "cpuid15";
	}
	if (!cpuid_hz && maxleaf >= 0x16) {
		rc_cpuid(0x16, 0, &a, &b, &c, &d);
		if (a & 0xFFFF) {                         /* processor base frequency in MHz */
			cpuid_hz = (uint64_t)(a & 0xFFFF) * 1000000u;
			cpuid_src = "cpuid16";
		}
	}

	int have_hpet = ax_hpet_present();
	uint64_t meas = measure(have_hpet);
	const char *meas_src = have_hpet ? "hpet" : "pit";
	if (!meas && have_hpet) {              /* HPET present but not ticking: fall back to PIT */
		meas = measure(0);
		meas_src = "pit";
	}

	uint64_t freq;
	const char *src;
	if (cpuid_hz && (!meas || agrees(cpuid_hz, meas))) {
		freq = cpuid_hz;
		src = cpuid_src;
	} else if (meas) {
		if (cpuid_hz)
			ax_log(AX_LOG_WARN, "tsc: %s says %lu Hz but %s measured %lu Hz, using measured",
			       cpuid_src, (unsigned long)cpuid_hz, meas_src, (unsigned long)meas);
		freq = meas;
		src = meas_src;
	} else {
		/* tsc_freq is 0 here (a calibrated clock returned at the top), so a retry is allowed. */
		ax_log(AX_LOG_ERR, "tsc: no usable frequency source");
		return -1;
	}
	ns_offset = __atomic_load_n(&soft_ns, __ATOMIC_RELAXED);   /* never go backwards at takeover */
	tsc_base = rc_rdtsc();
	tsc_src = src;
	COMPILER_BARRIER();
	__atomic_store_n(&tsc_freq, freq, __ATOMIC_RELEASE);       /* publish last */
	ax_log(AX_LOG_INFO, "tsc: %lu Hz via %s, invariant=%d", (unsigned long)freq, src, tsc_inv);
	return 0;
}

uint64_t ax_refclk_ns(void)
{
	uint64_t hz = __atomic_load_n(&tsc_freq, __ATOMIC_ACQUIRE);
	if (!hz)
		return __atomic_add_fetch(&soft_ns, SOFT_STEP_NS, __ATOMIC_RELAXED);
	return ns_offset + ax_cycles_to_ns(rc_rdtsc() - tsc_base, hz);
}

void ax_refclk_delay_us(uint32_t us)
{
	uint64_t hz = __atomic_load_n(&tsc_freq, __ATOMIC_ACQUIRE);
	if (hz) {
		uint64_t end = rc_rdtsc() + ax_tsc_hz_from_ticks(us, 1000000u, hz);
		while ((int64_t)(rc_rdtsc() - end) < 0)
			rc_pause();
		return;
	}
	uint32_t us_total = us;
	while (us) {                                /* before calibration: PIT windows */
		uint32_t n = us > 50000 ? 50000 : us;
		if (ax_pit_wait_us(n))
			break;                      /* no working PIT: give up waiting for real */
		us -= n;
	}
	__atomic_add_fetch(&soft_ns, (uint64_t)us_total * 1000u, __ATOMIC_RELAXED);   /* keep the synthetic clock consistent with the request */
}

#ifdef AX_REFCLK_HOST_TEST
/* Host tests only: forget all state so each scenario starts from power-on. */
void ax_clock_reset_for_test(void)
{
	tsc_freq = 0; tsc_base = 0; tsc_src = "none"; tsc_inv = 0; soft_ns = 0; ns_offset = 0;
}
#endif
