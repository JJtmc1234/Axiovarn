/* SPDX-License-Identifier: MIT */
/* Host test: kernel/sched/wait_bind.c (axfs/wait.h binder) on W08's REAL scheduler (real context switches) and
 * L05-W09's real wait queues. Only the timer is stubbed (ticks advanced by hand). The scenarios are a tty-style
 * blocking read: data, timeout (VTIME), interrupt by a signal, and the lost-wakeup window. HOST-TESTED only:
 * no IRQ, no tick preemption. The binder source is #included so slot_of() is reachable and mutations of
 * kernel/sched/wait_bind.c are what gets tested. L05-W09. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/preempt.h>
#include "../../../kernel/sched/wait_bind.c"

static int pass, fail;
#define CHECK(name, cond) do { if (cond) { pass++; printf("AXV-TEST PASS wait_bind.%s\n", name); } \
	else { fail++; printf("AXV-TEST FAIL wait_bind.%s (line %d)\n", name, __LINE__); } } while (0)

static uint64_t ticks_now; static uint32_t hz = 100;
uint64_t ax_ticks(void) { return ticks_now; }
uint32_t ax_timer_hz(void) { return hz; }
void ax_timer_set_tick_hook(struct ax_regs *(*h)(struct ax_regs *)) { (void)h; }

static void drain(void) { for (int i = 0; i < 1000 && ax_sched_ready_count(); i++) ax_sched_yield(); }
static void settle(void) { for (int i = 0; i < 8; i++) ax_sched_yield(); }
static void end(int rc) { printf("AXV-TEST END wait_bind pass=%d fail=%d skip=0\n", pass, fail); exit(rc); }

/* a character device in the style of tty.c: a byte counter and a wait channel (the device address itself) */
struct dev { volatile int avail; };
static int has_data(void *a) { return ((struct dev *)a)->avail > 0; }

struct rd { struct dev *d; uint64_t ms; volatile int rc, done, started; };
static struct rd R[4];
/* tty read: ms == 0 -> blocking (ax_wait_until), else VTIME-style (ax_wait_until_ms). 1 byte, <0 error, 0 timeout */
static void reader(void *a)
{
	struct rd *r = a;
	r->started = 1;
	int w = r->ms ? ax_wait_until_ms(r->d, has_data, r->d, r->ms) : ax_wait_until(r->d, has_data, r->d);
	if (w < 0) r->rc = w;
	else if (w == 0 && r->ms) r->rc = 0;                 /* timeout */
	else if (has_data(r->d)) { r->d->avail--; r->rc = 1; } /* data */
	else r->rc = 0;                                      /* woken without data: caller loops in real code */
	r->done = 1;
}
static void produce(void *a) { struct dev *d = a; d->avail++; ax_wake(d); }

/* lost-wakeup window: a check-then-sleep implementation gives up the CPU between its check and its sleep (a tick can do
 * that); the producer is READY behind the reader and runs exactly there */
static struct ax_waitq naive_q = AX_WAITQ_INIT;
static void reader_window_bind(void *a)       /* correct API: check + enqueue + block is ONE IRQ-off step */
{
	struct rd *r = a;
	r->started = 1;
	/* No yield here. The producer thread is already READY behind this one, so it runs the moment this thread
	 * gives up the CPU. With a check-then-sleep implementation that moment is BETWEEN the check and the sleep
	 * (the window); with the real one the thread is already queued when it gives up the CPU. */
	r->rc = ax_wait_until(r->d, has_data, r->d);
	r->done = 1;
}
static void reader_window_naive(void *a)      /* the OLD documented pattern: while (!cond) wait(q) */
{
	struct rd *r = a;
	r->started = 1;
	while (!has_data(r->d)) {
		ax_sched_yield();                       /* WINDOW between the check and the enqueue */
		ax_waitq_wait(&naive_q, AX_WAIT_FOREVER);
	}
	r->rc = 1; r->done = 1;
}
static void produce_naive(void *a) { struct dev *d = a; d->avail++; ax_waitq_wake_all(&naive_q); }

/* waiter on an explicit channel address (used to put two channels into one hash slot) */
struct wch { struct dev *d; void *chan; volatile int rc, done; };
static struct wch W[2];
static void wthread(void *a) { struct wch *w = a; w->rc = ax_wait_until(w->chan, has_data, w->d); w->done = 1; }

static void reset(void) { memset((void *)R, 0, sizeof R); }

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);            /* an abort must not swallow the lines printed so far */
	prctl(PR_SET_DUMPABLE, 0);
	if (prctl(PR_GET_DUMPABLE) != 0) { printf("AXV-TEST FAIL wait_bind.dumpable-not-cleared\n"); return 1; }
	printf("AXV-TEST BEGIN wait_bind\n");
	ax_sched_init();

	/* 1. data wakes a blocked reader (ax_wait_until) */
	static struct dev d1; reset(); R[0].d = &d1;
	struct ax_thread *t1 = ax_thread_create("r1", reader, &R[0]); settle();
	CHECK("data_reader_blocked", t1->state == AX_THREAD_BLOCKED && !R[0].done);
	ax_thread_create("p1", produce, &d1); drain(); settle();
	CHECK("data_reader_woken_with_byte", R[0].done && R[0].rc == 1 && d1.avail == 0);
	if (fail) end(1);                            /* a stuck reader would make later sections meaningless */

	/* 1b. wake with nobody waiting is a no-op, and the state change is still seen at entry */
	static struct dev d1b; reset(); R[0].d = &d1b;
	ax_wake(&d1b);
	d1b.avail = 1; ax_wake(&d1b);
	ax_thread_create("r1b", reader, &R[0]); drain(); settle();
	CHECK("cond_true_at_entry_never_blocks", R[0].done && R[0].rc == 1);

	/* 2. timeout (VTIME): ms -> ticks, rounded up, deadline = now + ticks + 1 */
	static struct dev d2; reset(); R[0].d = &d2; R[0].ms = 50; ticks_now = 1000;
	struct ax_thread *t2 = ax_thread_create("r2", reader, &R[0]); settle();
	CHECK("timeout_reader_blocked", t2->state == AX_THREAD_BLOCKED && !R[0].done);
	ticks_now = 1005; CHECK("timeout_not_early", ax_waitq_expire(ticks_now) == 0); settle();
	CHECK("timeout_still_blocked", !R[0].done);
	ticks_now = 1006; CHECK("timeout_expires_one_waiter", ax_waitq_expire(ticks_now) == 1); drain(); settle();
	CHECK("timeout_rc_0", R[0].done && R[0].rc == 0);
	/* NON-multiple of the tick: 55 ms at 100 Hz is 5.5 ticks, rounded UP to 6; deadline = N + 6 + 1. Round-down (5 ticks)
	 * would expire at N+6: the 50 ms case above cannot tell the two apart. Exact tick numbers, N = 3000. */
	static struct dev d2c; reset(); R[0].d = &d2c; R[0].ms = 55; ticks_now = 3000;
	struct ax_thread *t2c = ax_thread_create("r2c", reader, &R[0]); settle();
	CHECK("ms55_reader_blocked", t2c->state == AX_THREAD_BLOCKED && !R[0].done);
	ticks_now = 3006; CHECK("ms55_not_expired_at_N_plus_6", ax_waitq_expire(ticks_now) == 0); settle();
	CHECK("ms55_still_blocked_at_N_plus_6", t2c->state == AX_THREAD_BLOCKED && !R[0].done);
	ticks_now = 3007; CHECK("ms55_expires_at_N_plus_7", ax_waitq_expire(ticks_now) == 1); drain(); settle();
	CHECK("ms55_rc_0", R[0].done && R[0].rc == 0);
	CHECK("ms_to_ticks_55_is_6", ax_ms_to_ticks(55) == 6);
	/* data before the timeout: returns 1, no stale timed node left */
	static struct dev d2b; reset(); R[0].d = &d2b; R[0].ms = 50; ticks_now = 2000;
	ax_thread_create("r2b", reader, &R[0]); settle();
	ax_thread_create("p2b", produce, &d2b); drain(); settle();
	CHECK("timeout_wait_woken_by_data", R[0].done && R[0].rc == 1);
	CHECK("timeout_no_stale_timed_node", ax_waitq_expire(1000000) == 0);
	if (fail) end(1);

	/* 3. interrupt by a signal: kernel-internal -AX_ERESTARTSYS becomes -AX_EINTR, never leaks */
	static struct dev d3; reset(); R[0].d = &d3;
	struct ax_thread *t3 = ax_thread_create("r3", reader, &R[0]); settle();
	CHECK("intr_reader_blocked", t3->state == AX_THREAD_BLOCKED);
	t3->sig_pending = 1;                          /* the signal layer: pending bit ... */
	CHECK("intr_interrupt_returned_1", ax_waitq_interrupt(t3, 0) == 1);   /* ... then the wake */
	drain(); settle();
	CHECK("intr_rc_is_minus_eintr", R[0].done && R[0].rc == -AX_EINTR);
	CHECK("intr_rc_not_erestartsys", R[0].rc != -AX_ERESTARTSYS);
	/* signal already pending at entry: no sleep at all */
	static struct dev d3b; reset(); R[0].d = &d3b; R[0].ms = 50;
	struct ax_thread *t3b = ax_thread_create("r3b", reader, &R[0]); t3b->sig_pending = 1; drain(); settle();
	CHECK("intr_pending_at_entry_ms_rc", R[0].done && R[0].rc == -AX_EINTR);
	if (fail) end(1);

	/* 4. no lost wakeup: the producer runs in the window between the reader's check and its sleep */
	static struct dev d4; reset(); R[0].d = &d4;
	struct ax_thread *t4 = ax_thread_create("r4", reader_window_bind, &R[0]);
	ax_thread_create("p4", produce, &d4);        /* queued behind r4: runs while r4 sits in the window */
	drain(); settle();
	CHECK("window_bind_not_lost", R[0].done && R[0].rc == 0 && t4->state != AX_THREAD_BLOCKED && d4.avail == 1);
	CHECK("window_bind_cond_true_after_wake", has_data(&d4));
	/* CONTROL: the same schedule with the OLD pattern loses the wakeup (reader sleeps forever). This shows the test
	 * can see a lost wakeup; it is a hazard demonstration, not a statement about wait_bind.c. */
	static struct dev d4n; reset(); R[1].d = &d4n;
	struct ax_thread *t4n = ax_thread_create("r4n", reader_window_naive, &R[1]);
	ax_thread_create("p4n", produce_naive, &d4n);
	drain(); settle();
	CHECK("control_naive_pattern_loses_wakeup", !R[1].done && t4n->state == AX_THREAD_BLOCKED && d4n.avail == 1);
	ax_waitq_wake_all(&naive_q); drain(); settle();         /* clean up: it re-checks and finishes */
	CHECK("control_naive_cleanup", R[1].done);
	if (fail) end(1);

	/* 5. two channels in the same hash slot: a wake on one is only spurious for the other, whose cond stays false */
	static char pool[16384]; void *ca = 0, *cb = 0;
	for (size_t i = 0; i < sizeof pool && !cb; i += 8)
		for (size_t j = i + 8; j < sizeof pool; j += 8)
			if (slot_of(&pool[i]) == slot_of(&pool[j])) { ca = &pool[i]; cb = &pool[j]; break; }
	CHECK("collision_pair_found", ca && cb && ca != cb && slot_of(ca) == slot_of(cb));
	if (!(ca && cb)) end(1);
	static struct dev da, db; reset(); R[0].d = &da; R[1].d = &db;
	/* the devices are the channels' conds, but wait on the colliding addresses via a wrapper */
	W[0].d = &da; W[0].chan = ca; W[1].d = &db; W[1].chan = cb;
	struct ax_thread *wa = ax_thread_create("wa", wthread, &W[0]);
	struct ax_thread *wb = ax_thread_create("wb", wthread, &W[1]); settle();
	CHECK("collision_both_blocked", wa->state == AX_THREAD_BLOCKED && wb->state == AX_THREAD_BLOCKED);
	db.avail = 1; ax_wake(cb); drain(); settle();       /* wakes the whole slot: A is spuriously woken */
	CHECK("collision_b_done", W[1].done && W[1].rc == 0);
	CHECK("collision_a_stays_asleep", !W[0].done);      /* its cond is still false: it re-queued, not returned */
	da.avail = 1; ax_wake(ca); drain(); settle();
	CHECK("collision_a_done_after_own_wake", W[0].done && W[0].rc == 0);
	if (fail) end(1);

	/* 6. wake_all semantics: three readers on one channel all return */
	static struct dev d6; reset(); R[0].d = R[1].d = R[2].d = &d6;
	for (int i = 0; i < 3; i++) ax_thread_create("r6", reader, &R[i]);
	settle(); d6.avail = 3; ax_wake(&d6); drain(); settle();
	CHECK("wake_all_three_readers", R[0].done && R[1].done && R[2].done && d6.avail == 0 && R[0].rc + R[1].rc + R[2].rc == 3);

	/* 7. the clock binder */
	ticks_now = 12345;
	CHECK("tty_now_ms_is_ax_now_ms", ax_tty_now_ms() == ax_now_ms() && ax_tty_now_ms() == 123450);
	CHECK("ms_zero_is_nonblocking", ax_wait_until_ms(&d6, has_data, &d6, 0) == 0);
	d6.avail = 1; CHECK("ms_zero_cond_true", ax_wait_until_ms(&d6, has_data, &d6, 0) == 1);

	end(fail ? 1 : 0);
	return 0;
}
