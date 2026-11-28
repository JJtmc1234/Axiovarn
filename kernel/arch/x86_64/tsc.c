/* TSC frequency, ax_clock_init and the TSC-based clock/delay (L04-W09). */
#include <ax/refclk.h>
#include <ax/log.h>
#include "refclk_hw.h"

#define SAMPLES      3
#define SAMPLE_MS    20u
#define AGREE_PCT    5u        /* CPUID value is trusted if within 5% of the measured one */

static uint64_t tsc_freq;
static uint64_t tsc_base;
static const char *tsc_src = "none";
static int tsc_inv;

uint64_t ax_tsc_hz(void) { return tsc_freq; }
int ax_tsc_invariant(void) { return tsc_inv; }
uint64_t ax_tsc_read(void) { return rc_rdtsc(); }
const char *ax_tsc_source(void) { return tsc_src; }

/* One TSC-cycles-per-reference measurement window. Returns Hz or 0. */
static uint64_t sample_once(int use_hpet)
{
	uint64_t delta;
	if (use_hpet) {
		uint64_t hz = ax_hpet_hz();
		uint64_t want = hz * SAMPLE_MS / 1000u;
		uint64_t h0 = ax_hpet_read();
		uint64_t t0 = rc_rdtsc();
		uint64_t spins = 0, h1;
		do {
			h1 = ax_hpet_read();
			if (++spins > 400000000ull)
				return 0;
		} while (((h1 - h0) & 0xFFFFFFFFull) < want);   /* works for 32 bit wrap too */
		uint64_t t1 = rc_rdtsc();
		return ax_tsc_hz_from_ticks(t1 - t0, (h1 - h0) & 0xFFFFFFFFull, hz);
	}
	uint32_t ticks = (uint32_t)((uint64_t)AX_PIT_HZ * SAMPLE_MS / 1000u);
	if (ax_pit_measure(ticks, &delta))
		return 0;
	return ax_tsc_hz_from_ticks(delta, ticks, AX_PIT_HZ);
}

/* Median of SAMPLES measurements rejects one outlier (SMI, VM exit storm). */
static uint64_t measure(int use_hpet)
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
	return s[SAMPLES / 2];
}

static int agrees(uint64_t a, uint64_t b)
{
	uint64_t d = a > b ? a - b : b - a;
	return d * 100u <= b * AGREE_PCT;
}

int ax_clock_init(void)
{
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

	if (cpuid_hz && (!meas || agrees(cpuid_hz, meas))) {
		tsc_freq = cpuid_hz;
		tsc_src = cpuid_src;
	} else if (meas) {
		if (cpuid_hz)
			ax_log(AX_LOG_WARN, "tsc: %s says %lu Hz but %s measured %lu Hz, using measured",
			       cpuid_src, (unsigned long)cpuid_hz, meas_src, (unsigned long)meas);
		tsc_freq = meas;
		tsc_src = meas_src;
	} else {
		tsc_freq = 0;
		tsc_src = "none";
		ax_log(AX_LOG_ERR, "tsc: no usable frequency source");
		return -1;
	}
	tsc_base = rc_rdtsc();
	ax_log(AX_LOG_INFO, "tsc: %lu Hz via %s, invariant=%d", (unsigned long)tsc_freq, tsc_src, tsc_inv);
	return 0;
}

uint64_t ax_refclk_ns(void)
{
	if (!tsc_freq)
		return 0;
	return ax_cycles_to_ns(rc_rdtsc() - tsc_base, tsc_freq);
}

void ax_refclk_delay_us(uint32_t us)
{
	if (tsc_freq) {
		uint64_t end = rc_rdtsc() + ax_tsc_hz_from_ticks(us, 1000000u, tsc_freq);
		while ((int64_t)(rc_rdtsc() - end) < 0)
			rc_pause();
		return;
	}
	while (us) {                                /* before calibration: PIT windows */
		uint32_t n = us > 50000 ? 50000 : us;
		if (ax_pit_wait_us(n))
			return;
		us -= n;
	}
}
