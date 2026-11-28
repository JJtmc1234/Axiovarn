/* ax/time.h - kernel timekeeping (tick/monotonic API). Owner: L04-W14.
 * Arch-neutral code (filesystems etc.) that only needs the wall clock includes
 * <ax/time_now.h> instead of this file. Implementation: time.c (W11),
 * lapic_timer.c (W08). */
#ifndef AX_TIME_H
#define AX_TIME_H

#include <stdint.h>
#include <ax/time_now.h>   /* ax_time_now(); arch-neutral code should include that header instead */

struct ax_regs;   /* only used by pointer below; no <ax/cpu.h> so this header stays arch-neutral */

#define AX_TIMER_DEFAULT_HZ 100u

/* Calibrate and start the periodic tick at 100 Hz (W08). Needs
 * lapic + irq initialised. Does not enable interrupts. */
void ax_timer_init(void);
/* Ticks since ax_timer_init. */
uint64_t ax_ticks(void);
/* Monotonic nanoseconds since ax_timer_init. */
uint64_t ax_time_ns(void);
/* Busy-wait/delay for us microseconds (monotonic clock based). */
void ax_delay_us(uint64_t us);
/* Current tick rate in Hz. */
uint32_t ax_timer_hz(void);
/* Change tick rate (1..1000 Hz); 100 Hz is the default. */
void ax_timer_set_hz(uint32_t hz);

/* Tick body, called by W08's tick handler (frame variant). Counts nothing itself (ticks come
 * from lapic_timer), runs the scheduler hook and returns the frame to resume. W11. */
struct ax_regs *ax_time_tick(struct ax_regs *frame);
/* Scheduler hook (L05), run from the tick IRQ with the interrupted frame; it returns the
 * frame to resume (same pointer = no switch). NULL clears it. Implemented in time.c (W11). */
void ax_timer_set_tick_hook(struct ax_regs *(*hook)(struct ax_regs *frame));

#endif
