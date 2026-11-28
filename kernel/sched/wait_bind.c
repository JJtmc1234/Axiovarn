/* SPDX-License-Identifier: GPL-3.0-only */
/* Binder: L07's axfs/wait.h (ax_wait_until, ax_wait_until_ms, ax_wake) on top of L05-W09's wait queues, plus
 * ax_tty_now_ms. Single CPU: IRQ-off is the lock, SMP locking is not designed (see README-preempt.md).
 *
 * A channel is an opaque pointer. It is hashed onto one of AX_WAIT_BIND_SLOTS wait queues; two channels in the
 * same slot only cause spurious wakeups, which the axfs contract allows (the wait keeps sleeping
 * until its OWN cond is true, so a spurious wake does not even reach the caller).
 *
 * Contract (kernel/fs/include/axfs/wait.h):
 *   ax_wait_until(chan, cond, arg)        0 cond true / woken, -AX_EINTR interrupted (signal, kill)
 *   ax_wait_until_ms(chan, cond, arg, ms) 1 cond true, 0 timeout, -AX_EINTR interrupted
 *   ax_wake(chan)                         wake every sleeper of the slot; any context, no sleeper = no-op
 *   cond runs with IRQs off in thread context (see ax/preempt.h): tiny, no blocking/alloc/printk.
 * All waits are interruptible (AX_WAITF_INTR); -AX_ERESTARTSYS never leaves this file: it becomes -AX_EINTR. */
#include <stdint.h>
#include <ax/preempt.h>
#include <ax/syscall.h>          /* AX_EINTR */
#include <axfs/wait.h>

#define AX_WAIT_BIND_SLOTS 64u

static struct ax_waitq slots[AX_WAIT_BIND_SLOTS];   /* zero-initialised == AX_WAITQ_INIT */

static struct ax_waitq *slot_of(void *chan)
{
	/* pointers are at least 8-aligned: drop the low bits, multiplicative hash, take the top 6 bits */
	uint64_t h = ((uint64_t)(uintptr_t)chan >> 3) * 0x9E3779B97F4A7C15ULL;
	return &slots[h >> 58];                         /* 64 slots = 6 bits */
}

int ax_wait_until(void *chan, int (*cond)(void *arg), void *arg)
{
	int r = ax_waitq_wait_cond_ex(slot_of(chan), cond, arg, AX_WAIT_FOREVER, AX_WAITF_INTR, 0);
	return r < 0 ? -AX_EINTR : 0;                   /* FOREVER: r is 1 (cond true) or -AX_ERESTARTSYS */
}

int ax_wait_until_ms(void *chan, int (*cond)(void *arg), void *arg, uint64_t ms)
{
	int r = ax_waitq_wait_cond_ex(slot_of(chan), cond, arg, ax_ms_to_ticks(ms), AX_WAITF_INTR, 0);
	return r < 0 ? -AX_EINTR : r;                   /* 1 cond true, 0 timeout */
}

void ax_wake(void *chan)
{
	ax_waitq_wake_all(slot_of(chan));
}

uint64_t ax_tty_now_ms(void)
{
	return ax_now_ms();
}
