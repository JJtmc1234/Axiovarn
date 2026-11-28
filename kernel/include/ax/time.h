/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/time.h - kernel timekeeping. Owner: L04-W14. Implementation: time.c (W11),
 * lapic_timer.c (W08). */
#ifndef AX_TIME_H
#define AX_TIME_H

#include <stdint.h>
#include <ax/cpu.h>

#define AX_TIMER_DEFAULT_HZ 100u

/* Calibrate and start the periodic tick at 100 Hz (W08). Needs
 * lapic + irq initialised. Does not enable interrupts. */
void ax_timer_init(void);
/* Ticks since ax_timer_init. */
uint64_t ax_ticks(void);
/* Monotonic nanoseconds since ax_timer_init. */
uint64_t ax_time_ns(void);
/* Busy-wait for at least us microseconds of wall time. Usable at any point of
 * boot, with interrupts on or off, before or after ax_timer_init(): until the
 * time source is calibrated it uses the platform's reference clock instead of
 * the TSC, so it is slower to start but never returns early (drivers can rely
 * on it for polling timeouts). It does not sleep and does not need ticks. */
void ax_delay_us(uint64_t us);
/* Current tick rate in Hz. */
uint32_t ax_timer_hz(void);
/* Change tick rate (1..1000 Hz); 100 Hz is the default. */
void ax_timer_set_hz(uint32_t hz);
/* Wall clock hook for filesystems (atime/mtime/ctime): seconds since 1970-01-01 UTC, 0 if no clock yet.
 * Added from agent/L04 (L07 stub contract). */
uint64_t ax_time_now(void);

/* Tick body, called by W08's tick handler (frame variant). Counts nothing itself (ticks come
 * from lapic_timer), runs the scheduler hook and returns the frame to resume. W11. */
struct ax_regs *ax_time_tick(struct ax_regs *frame);
/* Scheduler hook (L05), run from the tick IRQ with the interrupted frame; it returns the
 * frame to resume (same pointer = no switch). NULL clears it. Implemented in time.c (W11). */
void ax_timer_set_tick_hook(struct ax_regs *(*hook)(struct ax_regs *frame));

#endif
