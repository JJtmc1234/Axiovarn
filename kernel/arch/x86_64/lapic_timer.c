/* SPDX-License-Identifier: GPL-3.0-only */
/* LAPIC timer driver (T006, L04-W08).
 * Calibrates the timer against the reference clock (W09), then runs it in
 * periodic mode at the requested rate (default 100 Hz). The tick IRQ handler
 * increments a monotonic tick counter. */
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/irq.h>
#include <ax/log.h>
#include "lapic.h"  /* W05, arch private: lapic_read/lapic_write, LAPIC_LVT_TIMER etc. */
#include <ax/refclk.h>
#include <ax/lapic_timer.h>
#include <ax/time.h>


#define LVT_MASKED        (1u << 16)
#define LVT_PERIODIC      (1u << 17)
#define DIV_BY_16         0x3

#define CAL_WINDOW_US     10000u
#define AX_TIMER_MIN_HZ   10u
#define AX_TIMER_MAX_HZ   10000u

static volatile uint64_t tick_count;
static uint32_t timer_freq;   /* LAPIC timer input clock after divider, Hz */
static uint32_t timer_hz;
static int      timer_vector = -1;

/* Frame-returning handler (ax_irq_register_frame, proposal pending W10/W14).
 * The dispatcher sends the EOI BEFORE calling us and runs us with IF=0, so
 * the scheduler hook in ax_time_tick() may switch frames. We return the
 * frame to resume: the same pointer means no switch. Must not sleep or
 * allocate. */
static struct ax_regs *tick_handler(struct ax_regs *regs, void *arg)
{
	(void)arg;
	tick_count++;
	return ax_time_tick(regs);
}

static uint32_t calibrate(void)
{
	lapic_write(LAPIC_TIMER_DIV, DIV_BY_16);
	lapic_write(LAPIC_LVT_TIMER, LVT_MASKED);
	lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);
	ax_refclk_delay_us(CAL_WINDOW_US);
	uint32_t remaining = lapic_read(LAPIC_TIMER_CUR);
	lapic_write(LAPIC_TIMER_INIT, 0);
	uint64_t elapsed = 0xFFFFFFFFu - remaining;
	return (uint32_t)(elapsed * 1000000ull / CAL_WINDOW_US);
}

void ax_lapic_timer_set_hz(uint32_t hz)
{
	if (!timer_freq || hz < AX_TIMER_MIN_HZ || hz > AX_TIMER_MAX_HZ) {
		ax_log(AX_LOG_ERR, "lapic_timer: bad hz %u", hz);
		return;
	}
	uint32_t count = timer_freq / hz;
	if (count == 0)
		return;
	timer_hz = hz;
	lapic_write(LAPIC_TIMER_DIV, DIV_BY_16);
	lapic_write(LAPIC_LVT_TIMER, (uint32_t)timer_vector | LVT_PERIODIC);
	lapic_write(LAPIC_TIMER_INIT, count);
}

void ax_lapic_timer_init(void)
{
	timer_vector = ax_irq_alloc_vector();
	if (timer_vector < 0 || ax_irq_register_frame((uint8_t)timer_vector, tick_handler, 0) < 0) {
		ax_log(AX_LOG_ERR, "lapic_timer: no vector");
		return;
	}
	timer_freq = calibrate();
	if (timer_freq == 0) {
		ax_log(AX_LOG_ERR, "lapic_timer: calibration failed");
		return;
	}
	ax_log(AX_LOG_INFO, "lapic_timer: %u Hz (div 16), vector %d",
	       timer_freq, timer_vector);
	ax_lapic_timer_set_hz(AX_TIMER_DEFAULT_HZ);
}

uint64_t ax_lapic_timer_ticks(void) { return tick_count; }
uint32_t ax_lapic_timer_hz(void)    { return timer_hz; }
uint32_t ax_lapic_timer_freq(void)  { return timer_freq; }
