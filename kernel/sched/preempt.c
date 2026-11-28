/* SPDX-License-Identifier: GPL-3.0-only */
/* Timer-tick preemption and time slices. L05-W09. See ax/preempt.h. */
#include <ax/preempt.h>
#include <ax/cpu.h>


static uint32_t slice_len = AX_SCHED_SLICE_TICKS;
static uint32_t slice_left = AX_SCHED_SLICE_TICKS;
static uint64_t last_switches;
static int preempt_off;
static int resched_pending;
static ax_user_return_fn user_return;

void ax_sched_set_user_return_hook(ax_user_return_fn fn) { user_return = fn; }

void ax_sched_set_slice(uint32_t ticks) { slice_len = ticks ? ticks : 1; }
uint32_t ax_sched_slice(void) { return slice_len; }
int ax_preempt_count(void) { return preempt_off; }

void ax_preempt_init(void)
{
	slice_left = slice_len;
	last_switches = ax_sched_switch_count();
	ax_timer_set_tick_hook(ax_sched_tick);
}

struct ax_regs *ax_sched_tick(struct ax_regs *frame)
{
	/* The ISR runs with IF=0, so the scheduler's save/restore leaves it off. */
	ax_waitq_expire(ax_ticks());

	uint64_t sw = ax_sched_switch_count();
	if (sw != last_switches) {        /* a switch happened since last tick: fresh slice */
		last_switches = sw;
		slice_left = slice_len;
	}

	struct ax_thread *cur = ax_sched_current();
	int idle = (cur == ax_sched_idle_thread());
	if (!idle && slice_left > 0) slice_left--;

	if (ax_sched_ready_count() && (idle || slice_left == 0)) {
		if (preempt_off) {
			resched_pending = 1;
		} else {
			slice_left = slice_len;
			ax_sched_yield();         /* returns when this thread is scheduled again */
			last_switches = ax_sched_switch_count();
		}
	}

	/* Signal delivery point (b). LAST, after any yield: the thread may have been off the CPU for many ticks and
	 * signals may have arrived meanwhile. Only ring-3 frames (cs RPL != 0); a ring-0 tick (including a syscall in
	 * progress) never delivers, the syscall exit does. One load on the hot path. */
	if (user_return && !preempt_off && (frame->cs & 3) && ax_sched_current()->sig_pending)
		frame = user_return(frame);
	return frame;
}

void ax_preempt_disable(void)
{
	uint64_t f = ax_sched_irq_save();
	preempt_off++;
	ax_sched_irq_restore(f);
}

void ax_preempt_enable(void)
{
	uint64_t f = ax_sched_irq_save();
	int run = (--preempt_off == 0 && resched_pending);
	if (run) resched_pending = 0;
	ax_sched_irq_restore(f);
	if (run) ax_sched_yield();
}
