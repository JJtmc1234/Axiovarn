/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * axfs/wait.h - blocking hooks for filesystems (owner: L07-W04, placed here with W01's OK).
 * STUB CONTRACT: declarations only. Host tests implement them; L06's scheduler binds the real ones.
 *
 * ax_wait_until(chan, cond, arg): sleep until ax_wake(chan) is called, but only if cond(arg) is
 *   still false at the moment the caller is queued. The check and the enqueue are ONE atomic step
 *   with respect to ax_wake, so a wakeup that happens between the caller's own last check and
 *   the sleep cannot be lost. cond returns nonzero when the caller no longer needs to sleep. It
 *   runs with interrupts off: keep it to a few loads, no allocation, no sleeping, no calls out.
 *   Returns 0 when woken or when cond was already true (wakeups may be spurious: callers loop and
 *   re-check their real condition), or -AX_EINTR if the sleep was interrupted (signal, kill).
 * ax_wake(chan): wake every sleeper on chan. Safe with no sleepers. Callable after the state
 *   change that makes the condition true; IRQ-safe if the scheduler's wake is.
 *
 * ax_wait_until_ms(chan, cond, arg, ms): same, with a timeout. Returns 1 when cond was true, 0 on
 *   timeout, -AX_EINTR if interrupted. Used by W10; it shares the one wrapper below.
 *
 * Mapping onto L05-W09's wait queues (kernel/include/ax/preempt.h). DESIGN ONLY, not built or run
 * here. The real primitive is ax_waitq_wait_cond(q, cond, arg, timeout_ticks): it tests cond with
 * IRQs off as the last step on every path, so there is no lost-wakeup window. Do NOT use the older
 * `while (!cond) ax_waitq_wait(q, AX_WAIT_FOREVER)` pattern: it can miss a wake between the test
 * and the sleep. chan is hashed to a queue:
 *     static struct ax_waitq tbl[64];
 *     static struct ax_waitq *q_of(void *chan) { return &tbl[hash(chan) % 64]; }
 *     int ax_wait_until(void *chan, int (*cond)(void *), void *arg) {
 *         int r = ax_waitq_wait_cond(q_of(chan), cond, arg, AX_WAIT_FOREVER);
 *         return r < 0 ? -AX_EINTR : 0;                // -AX_ERESTARTSYS maps to -AX_EINTR
 *     }
 *     int ax_wait_until_ms(void *chan, int (*cond)(void *), void *arg, uint64_t ms) {
 *         int r = ax_waitq_wait_cond(q_of(chan), cond, arg, ms_to_ticks(ms));
 *         return r < 0 ? -AX_EINTR : r;                // 1 cond true, 0 timeout
 *     }
 *     void ax_wake(void *chan) { ax_waitq_wake_all(q_of(chan)); }
 * Rules for cond (L05): runs in thread context with IRQs off, may run several times, is tested last
 * on every path, must be tiny (loads and compares only: no locks, no allocation, no printk, no
 * list walks), and may read IRQ-written state, which must then be volatile. Producers change the
 * state first and call ax_wake after. Sharing a queue between channels only causes spurious
 * wakeups, which this contract allows. Do not hold ax_preempt_disable() across a wait.
 */
#ifndef AXFS_WAIT_H
#define AXFS_WAIT_H

#include <stdint.h>

int  ax_wait_until(void *chan, int (*cond)(void *arg), void *arg);
int  ax_wait_until_ms(void *chan, int (*cond)(void *arg), void *arg, uint64_t ms);
void ax_wake(void *chan);

#endif
