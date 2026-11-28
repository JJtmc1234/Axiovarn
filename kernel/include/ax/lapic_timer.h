/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/lapic_timer.h - LAPIC periodic timer (lapic_timer.c; W08). Agreed W08<->W11. */
#ifndef AX_LAPIC_TIMER_H
#define AX_LAPIC_TIMER_H
#include <stdint.h>

/* Calibrate against the reference clock (ax_clock_init must have run), register the
 * tick vector via ax_irq_alloc_vector()+ax_irq_register(), start periodic mode at 100 Hz. */
void ax_lapic_timer_init(void);
void ax_lapic_timer_set_hz(uint32_t hz);
uint64_t ax_lapic_timer_ticks(void);
uint32_t ax_lapic_timer_hz(void);

#endif
