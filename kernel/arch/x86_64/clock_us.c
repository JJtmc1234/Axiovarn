/* SPDX-License-Identifier: GPL-3.0-only */
/* clock_us.c - ax_clock_us(), the microsecond clock for ax/delay.h. Owner: L11-W05 (T023).
 *
 * Thin wrapper over L04-W09's reference clock (ax/refclk.h, kernel/arch/x86_64/tsc.c):
 * ax_clock_us() = ax_refclk_ns() / 1000. It does no calibration of its own.
 * Before ax_clock_init() has succeeded, ax_refclk_ns() returns 0, so ax_clock_us() returns
 * 0 and does not advance. Callers such as ax_poll_until_us() must therefore not rely on timeouts
 * before the clock is initialised (the arch init code calls ax_clock_init() early).
 * Monotonic whenever ax_refclk_ns() is. Not SMP/interrupt specific: reads the TSC only. */
#include <stdint.h>

uint64_t ax_refclk_ns(void); /* ax/refclk.h, L04-W09; prototype repeated so this file stands alone */

uint64_t ax_clock_us(void)
{
	return ax_refclk_ns() / 1000u;
}
