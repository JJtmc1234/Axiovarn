/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/core/delay.c - busy-wait delays. Owner: L11-W06.
 *
 * ax_udelay is ax_delay_us() (ax/time.h, L04: correct at any boot stage, so it
 * works before ax_clock_init). ax_mdelay loops ax_udelay in 1 ms steps.
 * ax_poll_until_us is timed against ax_clock_us() (L11-W05: microseconds; reads 0
 * and does not advance before ax_clock_init) with an ax_delay_us fallback.
 *
 * Wraparound / overflow: elapsed time is unsigned 64-bit (now - start), correct
 * across UINT64_MAX; 32-bit arguments are widened before any comparison or
 * multiply, and ax_mdelay loops in 1 ms steps, so nothing overflows.
 *
 * Stuck clock: a poll that sees the same value as the previous one is charged
 * 1 us via ax_delay_us(1). The elapsed
 * time is the hybrid max(clock delta, charged us), so a frozen clock still
 * times out, and a normal clock is never cut short by the poll count.
 *
 * ax_poll_until_us: polls cond once per iteration; after the deadline it polls
 * once more (a slow cond() is not a false timeout), except timeout_us == 0,
 * which is exactly one poll.
 * Limits (v1): busy-wait only; ax_clock_us() must be monotonic (a backward
 * step shortens the wait). Not interrupt- or SMP-specific.
 */
#include <ax/delay.h>
#include <ax/time.h>

#if defined(__x86_64__) || defined(__i386__)
#define AX_CPU_RELAX() __builtin_ia32_pause()
#else
#define AX_CPU_RELAX() ((void)0)
#endif

/* Charge 1 us of wall time for a poll where the clock did not move. */
static void stalled_step(void)
{
	ax_delay_us(1);
}

void ax_udelay(uint32_t us)
{
	if (us)
		ax_delay_us(us);
}

void ax_mdelay(uint32_t ms)
{
	while (ms--)
		ax_udelay(1000);
}

bool ax_poll_until_us(bool (*cond)(void *), void *arg, uint32_t timeout_us)
{
	uint64_t timeout = timeout_us;
	uint64_t start = ax_clock_us();
	uint64_t last = start, charged = 0;

	for (;;) {
		uint64_t now, delta;

		if (cond(arg))
			return true;
		if (timeout == 0)
			return false;
		now = ax_clock_us();
		delta = now - start;
		if (now == last) {
			stalled_step();
			charged++;
		} else {
			last = now;
			AX_CPU_RELAX();
		}
		if (delta >= timeout || charged >= timeout)
			return cond(arg); /* final poll after the deadline */
	}
}
