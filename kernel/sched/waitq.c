/* SPDX-License-Identifier: GPL-3.0-only */
/* Wait queues, sleep, timed and interruptible waits. L05-W09. Single CPU: IRQs off protects all
 * lists (no SMP locking is designed). Waiter nodes live on the blocked thread's stack.
 * Lock order: waitq -> sched only; the scheduler never calls back into this file. */
#include <ax/preempt.h>
#include <ax/errno_internal.h>

#define INTR_RC (-AX_ERESTARTSYS)

static struct ax_waiter *timed_head;   /* sorted by deadline, ascending */

static void q_remove(struct ax_waiter *w)
{
	struct ax_waitq *q = w->q;
	if (!q) return;
	if (w->qprev) w->qprev->qnext = w->qnext; else q->head = w->qnext;
	if (w->qnext) w->qnext->qprev = w->qprev; else q->tail = w->qprev;
	w->q = NULL; w->qnext = w->qprev = NULL;
}

static void timed_insert(struct ax_waiter *w)
{
	struct ax_waiter *p = NULL, *c = timed_head;
	while (c && c->deadline <= w->deadline) { p = c; c = c->tnext; }  /* FIFO among equals */
	w->tprev = p; w->tnext = c;
	if (c) c->tprev = w;
	if (p) p->tnext = w; else timed_head = w;
	w->timed = 1;
}

static void timed_remove(struct ax_waiter *w)
{
	if (!w->timed) return;
	if (w->tprev) w->tprev->tnext = w->tnext; else timed_head = w->tnext;
	if (w->tnext) w->tnext->tprev = w->tprev;
	w->timed = 0; w->tnext = w->tprev = NULL;
}

/* Take w out of every list and detach it from its thread. After this nobody can find it (a later
 * ax_waitq_interrupt sees thread->waiter == NULL). ax_thread_exit panics if thread->waiter != NULL,
 * so EVERY path that ends a wait goes through here. */
static void waiter_unlink(struct ax_waiter *w, int result)
{
	q_remove(w);
	timed_remove(w);
	w->thread->waiter = NULL;
	w->result = result;
}

/* Complete a waiter on behalf of another context (waker, tick expiry, signal) and make its thread READY.
 * An INTR waiter sleeps in ax_sched_block_intr: only an interruption uses ax_sched_wake_intr (so
 * block_intr reports -AX_ERESTARTSYS); a normal wake or expiry uses the plain wake and block_intr returns 0.
 * FATAL-only waiters sleep in plain ax_sched_block and are always woken with the plain wake. */
static void waiter_finish(struct ax_waiter *w, int result)
{
	struct ax_thread *t = w->thread;
	unsigned flags = w->flags;
	waiter_unlink(w, result);
	if (result == INTR_RC && (flags & AX_WAITF_INTR)) ax_sched_wake_intr(t);
	else ax_sched_wake(t);
}

void ax_waitq_init(struct ax_waitq *q) { q->head = q->tail = NULL; }
int ax_waitq_empty(const struct ax_waitq *q) { return q->head == NULL; }

/* Core of every wait. IRQs are off for the whole call, so the cond check, the enqueue and the block cannot
 * be split by an IRQ or a tick (single CPU): a wake issued after the state change always finds the waiter.
 * Return: non-cond: 0 woken, -1 timeout, -AX_ERESTARTSYS interrupted. cond: 1 cond true, -1 timeout with
 * cond false, -AX_ERESTARTSYS interrupted with cond false. The cond is tested LAST on every path, i.e.
 * after a wake, a timeout and an interruption, so a condition that became true wins over all of them. */
static int wait_core(struct ax_waitq *q, int (*cond)(void *), void *arg, uint64_t timeout,
                     unsigned flags, uint64_t *remaining)
{
	struct ax_thread *me = ax_sched_current();
	struct ax_waiter w;
	int timed = (timeout != AX_WAIT_FOREVER);
	uint64_t deadline = 0;
	int rc;

	uint64_t f = ax_sched_irq_save();
	if (timed) deadline = ax_ticks() + timeout + 1;   /* +1: the current tick is partly gone */
	w.thread = me; w.q = NULL; w.qnext = w.qprev = NULL; w.tnext = w.tprev = NULL;
	w.deadline = deadline; w.timed = 0; w.flags = flags; w.result = 0;
	int first = 1;
	int last = 0;                                     /* result of the previous sleep */

	for (;;) {
		if (cond && cond(arg)) { rc = 1; break; }
		if (first) {
			if (timed && timeout == 0) { rc = -1; break; }   /* do not block */
		} else if (last == INTR_RC) { rc = INTR_RC; break; }
		else if (last == -1) { rc = -1; break; }
		else if (!cond) { rc = 0; break; }                  /* woken */
		else if (timed && ax_ticks() >= deadline) { rc = -1; break; }   /* spurious wake, deadline passed */
		first = 0;

		/* enqueue; the node is findable through me->waiter while it is linked */
		w.result = 1;
		if (q) {
			w.q = q; w.qnext = NULL; w.qprev = q->tail;
			if (q->tail) q->tail->qnext = &w; else q->head = &w;
			q->tail = &w;
		}
		if (timed) timed_insert(&w);
		me->waiter = &w;

		while (w.result == 1) {
			if (flags & AX_WAITF_INTR) {
				/* -AX_ERESTARTSYS here means sig_pending was set at entry (no sleep) or wake_intr woke us.
				 * In the first case nobody finished the waiter: do it ourselves, never retry (a pending
				 * signal would make every retry return at once). */
				if (ax_sched_block_intr() < 0 && w.result == 1)
					waiter_unlink(&w, INTR_RC);
			} else {
				/* FATAL-only and plain waits: plain block, a non-fatal pending signal must not end them. */
				ax_sched_block();
			}
		}
		last = w.result;
	}

	if (remaining) {
		uint64_t now = ax_ticks();
		*remaining = (timed && deadline > now + 1) ? deadline - now - 1 : 0;
	}
	ax_sched_irq_restore(f);
	return rc;
}

int ax_waitq_wait_ex(struct ax_waitq *q, uint64_t timeout_ticks, unsigned flags, uint64_t *remaining)
{
	return wait_core(q, 0, 0, timeout_ticks, flags, remaining);
}

int ax_waitq_wait(struct ax_waitq *q, uint64_t timeout_ticks)
{
	return wait_core(q, 0, 0, timeout_ticks, 0, 0);
}

int ax_waitq_wait_cond_ex(struct ax_waitq *q, int (*cond)(void *arg), void *arg, uint64_t timeout_ticks,
                          unsigned flags, uint64_t *remaining)
{
	int rc = wait_core(q, cond, arg, timeout_ticks, flags, remaining);
	return rc == -1 ? 0 : rc;          /* cond API: 1 true, 0 timeout */
}

int ax_waitq_wait_cond(struct ax_waitq *q, int (*cond)(void *arg), void *arg, uint64_t timeout_ticks)
{
	return ax_waitq_wait_cond_ex(q, cond, arg, timeout_ticks, 0, 0);
}

uint64_t ax_now_ms(void)
{
	return ax_ticks() * 1000 / ax_timer_hz();
}

uint64_t ax_ms_to_ticks(uint64_t ms)
{
	if (ms == AX_WAIT_FOREVER) return AX_WAIT_FOREVER;
	uint64_t hz = ax_timer_hz();
	if (ms > (AX_WAIT_FOREVER - 999) / hz) return AX_WAIT_FOREVER - 1;   /* would overflow: "very long" */
	return (ms * hz + 999) / 1000;                                       /* round up */
}

int ax_waitq_wait_cond_ms(struct ax_waitq *q, int (*cond)(void *arg), void *arg, uint64_t ms)
{
	return ax_waitq_wait_cond(q, cond, arg, ax_ms_to_ticks(ms));
}

int ax_waitq_wake_one(struct ax_waitq *q)
{
	uint64_t f = ax_sched_irq_save();
	struct ax_waiter *w = q->head;
	if (w) waiter_finish(w, 0);
	ax_sched_irq_restore(f);
	return w ? 1 : 0;
}

int ax_waitq_wake_all(struct ax_waitq *q)
{
	int n = 0;
	uint64_t f = ax_sched_irq_save();
	while (q->head) { waiter_finish(q->head, 0); n++; }
	ax_sched_irq_restore(f);
	return n;
}

/* Signal path (IRQ-safe, no allocation, never sleeps): end t's interruptible wait with -AX_ERESTARTSYS.
 * fatal=0 ends only AX_WAITF_INTR waits; fatal=1 also ends AX_WAITF_FATAL waits. Returns 1 if a wait was
 * ended, 0 if t is not waiting or its wait does not accept this interruption (then nothing changes; the
 * caller's pending bit is what a later wait sees). The waiter is unlinked BEFORE the wake, so a concurrent
 * wake_one can never pick it and lose the wakeup. */
int ax_waitq_interrupt(struct ax_thread *t, int fatal)
{
	int ended = 0;
	uint64_t f = ax_sched_irq_save();
	struct ax_waiter *w = t ? t->waiter : NULL;
	if (w && (w->flags & (fatal ? (AX_WAITF_INTR | AX_WAITF_FATAL) : AX_WAITF_INTR))) {
		waiter_finish(w, INTR_RC);
		ended = 1;
	}
	ax_sched_irq_restore(f);
	return ended;
}

/* Called from the tick hook with IRQs off. Returns the number timed out. */
int ax_waitq_expire(uint64_t now)
{
	int n = 0;
	while (timed_head && timed_head->deadline <= now) {
		waiter_finish(timed_head, -1);
		n++;
	}
	return n;
}

void ax_sleep_ticks(uint64_t ticks)
{
	if (ticks == 0) { ax_sched_yield(); return; }
	ax_waitq_wait(NULL, ticks);       /* no queue: only the timeout can end it */
}

int ax_sleep_ticks_intr(uint64_t ticks, uint64_t *remaining)
{
	int rc = wait_core(NULL, 0, 0, ticks, AX_WAITF_INTR, remaining);
	return rc == INTR_RC ? INTR_RC : 0;
}

void ax_sleep_ms(uint64_t ms)
{
	uint64_t ticks = ax_ms_to_ticks(ms);
	ax_sleep_ticks(ticks ? ticks : 1);
}
