/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/delay.h - busy-wait delays and a microsecond clock (T023, frozen API).
 * ax_clock_us is backed by the calibrated TSC (fallback documented in docs/DMA.md). */
#ifndef AX_DELAY_H
#define AX_DELAY_H
/* Boot stages: ax_clock_us() returns 0 until ax_clock_init() has run (it wraps ax_refclk_ns), so
 * ax_poll_until_us falls back to counting ax_delay_us steps before that. ax_udelay/ax_mdelay work at any
 * boot stage via ax_delay_us from ax/time.h. */
#include <stdbool.h>
#include <stdint.h>

void     ax_udelay(uint32_t us);
void     ax_mdelay(uint32_t ms);
uint64_t ax_clock_us(void);   /* monotonic microseconds */

/* Poll cond(arg) until true or timeout_us elapses. Returns true if the condition was met. */
bool     ax_poll_until_us(bool (*cond)(void *), void *arg, uint32_t timeout_us);
#endif
