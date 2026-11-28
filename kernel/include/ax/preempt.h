/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/preempt.h - timer-tick preemption, time slices, wait queues, sleep/wake.
 * Owner: L05-W09 (T008). Builds on ax/sched.h (L05-W08) and ax/time.h (L04).
 *
 * Model: single CPU. Each thread has its own kernel stack and the scheduler
 * switches with ax_ctx_switch. The tick hook therefore does NOT swap frames:
 * it calls ax_sched_yield() from inside the ISR (IF=0) and returns the frame it
 * was given. The ISR frame lives on the preempted thread's kernel stack, so
 * when that thread is switched back in, the hook returns and the common exit
 * path irets from the same frame. This works for ring-3 frames too, because a
 * ring-3 interrupt pushes its frame on the thread's RSP0 kernel stack.
 *
 * Wait queue and sleep nodes live on the waiting thread's stack: no allocation.
 * All entry points are safe with IRQs on or off (they save/restore the flag).
 */
/*
 * ---------------------------------------------------------------------------
 * API CONTRACT (for binders such as pipefs ax_wait/ax_wake). Single CPU.
 *
 * ax_waitq_wait(q, timeout_ticks)  -> 0 woken, -1 timed out
 *   - THREAD CONTEXT ONLY. May block. Never call from an IRQ handler, from the tick
 *     hook, or from the idle thread (id 0).
 *   - Never call it (or ax_sleep_*, ax_sched_yield, ax_sched_block) while preemption is
 *     disabled: the disable counter is global, not per thread, so another thread would
 *     run with preemption off.
 *   - timeout_ticks: AX_WAIT_FOREVER = no timeout; 0 = do not block, return -1 at once.
 *     A timeout is a LOWER bound: the deadline is ax_ticks()+timeout+1, and after expiry
 *     the thread is only READY and waits its turn in the run queue behind other threads
 *     (up to a slice each). Measured in QEMU: timeout 10 returned after 30 ticks with two
 *     CPU-bound threads running.
 *   - Wakeups are NOT sticky. A wake with nobody queued is lost.
 *   - LOST-WAKEUP WARNING (correction of an earlier version of this comment):
 *         while (!cond) ax_waitq_wait(q, AX_WAIT_FOREVER);       <-- NOT SAFE on its own
 *     is racy. The cond check happens BEFORE the waiter is enqueued; only enqueue+block are
 *     atomic. If an IRQ handler (or, after a tick preemption, a producer thread) changes the
 *     state and calls wake_one in that gap, it finds an empty queue, the wake is lost and the
 *     waiter blocks until its timeout (or forever). It is safe ONLY when the check and the
 *     wait are one IRQ-off region:   f = ax_sched_irq_save(); while (!cond) ax_waitq_wait(...);
 *     ax_sched_irq_restore(f);   (ax_waitq_wait keeps IF=0 and the recheck after a wake also
 *     runs with IF=0). The right API is ax_waitq_wait_cond() below: PLANNED, NOT CODED YET.
 *     This is argued from the single-CPU IRQ-off rule, it is not covered by a test.
 *   - A woken waiter is not guaranteed the condition still holds (another thread may
 *     have consumed it first): always recheck.
 *   - Enqueue and block happen atomically with IRQs off (no wake can slip in BETWEEN enqueue
 *     and block). That does not cover the caller's own cond check before the call (see above).
 *     IF is restored to its previous value on return.
 *   - q may be NULL (pure timed sleep, only the timeout ends it). That is ax_sleep_ticks.
 *   - FIFO: ax_waitq_wake_one wakes the longest waiter.
 *
 * ax_waitq_wake_one / ax_waitq_wake_all  -> number of waiters woken
 *   - Safe from thread context AND from IRQ handlers (IF is saved/restored; no sleeping,
 *     no allocation). Safe with preemption disabled.
 *   - They only make waiters READY. They never switch: the caller keeps the CPU until
 *     its next scheduling point (yield, block, slice end, preempt_enable).
 *   - Wake on an empty queue returns 0 and does nothing.
 *
 * PLANNED, NOT CODED (approved design, to be written after the preemption branch is merged):
 *   int ax_waitq_wait_cond(struct ax_waitq *q, int (*cond)(void *arg), void *arg, uint64_t timeout_ticks);
 *   static inline int ax_wait_until_ms(q, cond, arg, ms);   uint64_t ax_now_ms(void);
 *   Returns 1 = cond true, 0 = timeout with cond false, later -AX_ERESTARTSYS. IRQs are off for the
 *   whole call, so check+enqueue+block cannot be split; the deadline is absolute (spurious wakeups
 *   cannot extend it); cond is tested last on every path and before any interruption.
 *   COND CONTRACT: thread context only; called with IRQs OFF, possibly several times; short; no
 *   blocking, allocation, printk or sleeping lock; may read state written by IRQ handlers (volatile).
 *   PRODUCER CONTRACT: update the state FIRST, then ax_waitq_wake_one/wake_all (any context).
 *   ax_now_ms() = ax_ticks()*1000/ax_timer_hz(): monotonic uptime, resolution 1000/hz ms. It is only
 *   valid if nobody calls ax_timer_set_hz() at runtime (ticks are not rescaled): do not call it.
 *
 * ax_preempt_disable / ax_preempt_enable (nestable)
 *   - Only stops INVOLUNTARY switches by the tick. It is not a lock against IRQ handlers
 *     (use IRQ off for that). A tick that arrives while disabled is remembered; the
 *     outermost enable yields once if another thread is READY.
 *   - Rules: no blocking or yielding in between (see above). Keep it short.
 *
 * ax_sched_tick (the hook): runs in the timer ISR with IF=0 after EOI. Does not sleep,
 *   allocate or print. Calls ax_sched_yield() from inside the ISR and returns the same frame.
 *   The tick vector must not use an IST stack (it does not: only #DF and NMI do).
 * ---------------------------------------------------------------------------
 */
#ifndef AX_PREEMPT_H
#define AX_PREEMPT_H

#include <stdint.h>
#include <stddef.h>
#include <ax/sched.h>

struct ax_regs;                       /* ax/cpu.h (L04) */

/* L04 timer contract, repeated here so this header does not depend on which ax/time.h
 * (L04's timer API, L07's wall-clock stub, or the merged superset) is on the path.
 * Identical prototypes are legal C. Delete this block once L04's ax/time.h is on main
 * and include <ax/time.h> instead. */
uint64_t ax_ticks(void);
uint32_t ax_timer_hz(void);
void ax_timer_set_tick_hook(struct ax_regs *(*hook)(struct ax_regs *frame));


#define AX_SCHED_SLICE_TICKS  10      /* default time slice (100 ms at 100 Hz) */
#define AX_WAIT_FOREVER       (~0ULL)

/* --- tick hook (L04 contract: ax_timer_set_tick_hook) --- */

/* Install the hook with L04's ax_timer_set_tick_hook. Call after ax_sched_init
 * and ax_timer_init. */
void ax_preempt_init(void);

/* The hook itself: runs with IF=0 after EOI. Wakes expired sleepers, charges
 * the running thread's slice, yields if the slice ran out and another thread
 * is READY. Never sleeps or allocates. Returns `frame` (same pointer = resume
 * the interrupted context; this scheduler switches via kernel stacks). */
struct ax_regs *ax_sched_tick(struct ax_regs *frame);

/* Internal (waitq.c, used by the tick hook): time out waiters whose deadline <= now. */
int ax_waitq_expire(uint64_t now);

void ax_sched_set_slice(uint32_t ticks);      /* 1..; 0 is clamped to 1 */
uint32_t ax_sched_slice(void);

/* Disable/enable involuntary preemption (nestable). A tick that arrives while
 * disabled sets a pending flag; the matching enable yields. Not a lock against
 * IRQ handlers. */
void ax_preempt_disable(void);
void ax_preempt_enable(void);
int ax_preempt_count(void);

/* --- wait queues --- */

struct ax_waiter;
struct ax_waitq { struct ax_waiter *head, *tail; };

#define AX_WAITQ_INIT { 0, 0 }
void ax_waitq_init(struct ax_waitq *q);

/* Block the calling thread on q until woken or until timeout_ticks pass
 * (AX_WAIT_FOREVER = no timeout; 0 = do not block, return -1 at once).
 * Returns 0 if woken, -1 on timeout. Do NOT use as `while (!cond) ax_waitq_wait(...)`
 * unless the check and the wait are inside one IRQ-off region (lost wakeup, see the API
 * CONTRACT at the top of this file). Use ax_waitq_wait_cond() when it exists.
 * Must not be called from the idle thread or from an IRQ handler. */
int ax_waitq_wait(struct ax_waitq *q, uint64_t timeout_ticks);

/* Wake the oldest waiter / all waiters. Return the number woken. IRQ-safe. */
int ax_waitq_wake_one(struct ax_waitq *q);
int ax_waitq_wake_all(struct ax_waitq *q);
int ax_waitq_empty(const struct ax_waitq *q);

/* --- sleep --- */

/* Sleep at least `ticks` ticks (rounded up by one partial tick) / ms. */
void ax_sleep_ticks(uint64_t ticks);
void ax_sleep_ms(uint64_t ms);

/* Waiter node (on the waiter's stack). Opaque to callers. */
struct ax_waiter {
	struct ax_thread *thread;
	struct ax_waitq *q;               /* NULL once removed from its queue */
	struct ax_waiter *qnext, *qprev;  /* wait queue links */
	struct ax_waiter *tnext, *tprev;  /* timed list links */
	uint64_t deadline;
	int timed;                        /* on the timed list */
	int result;                       /* 0 woken, -1 timed out, 1 still waiting */
};

#endif
