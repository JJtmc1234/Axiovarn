/* SPDX-License-Identifier: GPL-3.0-only */
/* Wait queues, sleep, timed wait. L05-W09. Single CPU: IRQs off protects all
 * lists. Waiter nodes live on the blocked thread's stack. */
#include <ax/preempt.h>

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

void ax_waitq_init(struct ax_waitq *q) { q->head = q->tail = NULL; }
int ax_waitq_empty(const struct ax_waitq *q) { return q->head == NULL; }

int ax_waitq_wait(struct ax_waitq *q, uint64_t timeout_ticks)
{
	if (timeout_ticks == 0) return -1;
	struct ax_waiter w;
	w.thread = ax_sched_current();
	w.q = q; w.qnext = NULL; w.qprev = q ? q->tail : NULL;
	w.tnext = w.tprev = NULL; w.timed = 0; w.result = 1;

	uint64_t f = ax_sched_irq_save();
	if (q) {
		if (q->tail) q->tail->qnext = &w; else q->head = &w;
		q->tail = &w;
	}
	if (timeout_ticks != AX_WAIT_FOREVER) {
		/* +1: the current tick is partly gone, guarantee at least timeout_ticks. */
		w.deadline = ax_ticks() + timeout_ticks + 1;
		timed_insert(&w);
	}
	while (w.result == 1)          /* loop guards against a stray ax_sched_wake */
		ax_sched_block();
	ax_sched_irq_restore(f);
	return w.result;
}

/* Complete a waiter: unlink from both lists and make its thread READY. */
static void waiter_finish(struct ax_waiter *w, int result)
{
	q_remove(w);
	timed_remove(w);
	w->result = result;
	ax_sched_wake(w->thread);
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

void ax_sleep_ms(uint64_t ms)
{
	uint64_t hz = ax_timer_hz();
	uint64_t ticks = (ms * hz + 999) / 1000;   /* round up */
	ax_sleep_ticks(ticks ? ticks : 1);
}
