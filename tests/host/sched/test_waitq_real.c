/* SPDX-License-Identifier: MIT */
/* Host test: waitq.c on top of W08's REAL scheduler (sched.c, switch.c, real context switches on heap
 * stacks). Only the timer is stubbed (ticks are advanced by hand). L05-W09. HOST-TESTED only: no IRQ, no
 * preemption by a real tick, no ring 3. The stubbed-scheduler test (test_preempt.c) covers the list logic;
 * this one proves the pieces fit W08's block_intr/wake_intr/thread->waiter contract, including that a thread
 * that finished its waits exits without tripping the ax_thread_exit panic. */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/preempt.h>

long stub_live_allocs(void);
static int pass, fail;
#define CHECK(name, cond) do { if (cond) { pass++; printf("AXV-TEST PASS waitq_real.%s\n", name); } \
	else { fail++; printf("AXV-TEST FAIL waitq_real.%s (line %d)\n", name, __LINE__); } } while (0)

static uint64_t ticks_now; static uint32_t hz = 100;
uint64_t ax_ticks(void) { return ticks_now; }
uint32_t ax_timer_hz(void) { return hz; }
void ax_timer_set_tick_hook(struct ax_regs *(*h)(struct ax_regs *)) { (void)h; }

static void drain(void) { for (int i = 0; i < 1000 && ax_sched_ready_count(); i++) ax_sched_yield(); }
static void settle(void) { for (int i = 0; i < 8; i++) ax_sched_yield(); }

static struct ax_waitq q = AX_WAITQ_INIT;
static struct ax_thread *T1, *T2;
static volatile int r1, r2, done1, done2, flag;
static volatile uint64_t rem1;

/* 1. interrupt ends an INTR wait; the thread then exits with waiter == NULL (else ax_panic aborts the test) */
static void w_intr(void *a) { (void)a; r1 = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, (uint64_t *)&rem1); done1 = 1; }
static void s_intr(void *a)  { (void)a; r2 = ax_waitq_interrupt(T1, 0); }

/* 2. sig_pending at entry */
static void w_pending(void *a) { (void)a; ax_sched_current()->sig_pending = 1; r1 = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, 0);
	r2 = ax_waitq_empty(&q) && ax_sched_current()->waiter == NULL; ax_sched_current()->sig_pending = 0; done1 = 1; }

/* 3. FATAL wait with a non-fatal signal pending sleeps and stays asleep until interrupt(t, 1) */
static volatile uint64_t sw_before, sw_after;
static void w_fatal(void *a) { (void)a; ax_sched_current()->sig_pending = 1;
	r1 = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_FATAL, 0); ax_sched_current()->sig_pending = 0; done1 = 1; }
static void s_fatal(void *a)
{
	(void)a;
	sw_before = T1->switches;
	for (int i = 0; i < 20; i++) ax_sched_yield();
	sw_after = T1->switches;
	r2 = ax_waitq_interrupt(T1, 0) * 10;                       /* non-fatal: no effect */
	for (int i = 0; i < 5; i++) ax_sched_yield();
	flag = (T1->state == AX_THREAD_BLOCKED && !done1);
	r2 += ax_waitq_interrupt(T1, 1);                           /* fatal: ends it */
}

/* 4. interrupt T1 then wake_one: the wake goes to T2, it is not lost on T1 */
static void w_second(void *a) { (void)a; r2 = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, 0); done2 = 1; }
static volatile int lw_q_only_second, lw_t2_blocked_after_interrupt, lw_t2_ready_after_wake, lw_empty_after_wake;
static void s_lost(void *a)
{
	(void)a;
	/* Checked HERE, while T1 has not run yet and its (possibly stale) node would still be live: a wait queue that
	 * still holds the interrupted waiter must fail as a clean CHECK, not as a use-after-return abort later. */
	flag = ax_waitq_interrupt(T1, 0);
	lw_q_only_second = 0;
	{ struct ax_waitq probe = q; lw_q_only_second = (probe.head != NULL && probe.head->thread == T2 && probe.head == probe.tail); }
	lw_t2_blocked_after_interrupt = (T2->state == AX_THREAD_BLOCKED);
	flag += 10 * ax_waitq_wake_one(&q);
	lw_t2_ready_after_wake = (T2->state != AX_THREAD_BLOCKED);   /* the wake reached the SECOND waiter */
	lw_empty_after_wake = ax_waitq_empty(&q);
}

/* 4b. wake_one wakes exactly ONE waiter (the first in FIFO order); the second stays queued and blocked until the next
 * wake_one. (A wake_one that woke everybody would pass every test above: they never have two live waiters.) */
static volatile int wo_t1_ready, wo_t2_blocked, wo_q_has_second, wo_ret1, wo_ret2, wo_empty_end;
static void s_wake_once(void *a)
{
	(void)a;
	wo_ret1 = ax_waitq_wake_one(&q);
	wo_t1_ready = (T1->state != AX_THREAD_BLOCKED);
	wo_t2_blocked = (T2->state == AX_THREAD_BLOCKED);
	{ struct ax_waitq probe = q; wo_q_has_second = (probe.head != NULL && probe.head->thread == T2 && probe.head == probe.tail); }
	if (!(wo_t1_ready && wo_t2_blocked && wo_q_has_second)) return;   /* do not wake the rest: report as CHECKs */
	wo_ret2 = ax_waitq_wake_one(&q);
	wo_empty_end = ax_waitq_empty(&q);
}

/* 5. cond */
static int cond_flag_fn(void *a) { return *(volatile int *)a; }
static volatile int cflag;
static void w_cond(void *a) { (void)a; r1 = ax_waitq_wait_cond(&q, cond_flag_fn, (void *)&cflag, AX_WAIT_FOREVER); done1 = 1; }
static void s_cond(void *a) { (void)a; cflag = 1; ax_waitq_wake_one(&q); }
/* producer runs BEFORE the waiter ever blocks: state already true at entry, no wake needed */
static void s_cond_early(void *a) { (void)a; cflag = 1; }

/* 6. timed waits: expire by hand */
static void w_timed(void *a) { (void)a; r1 = ax_waitq_wait(&q, 5); done1 = 1; }
static void w_timed_cond(void *a) { (void)a; r1 = ax_waitq_wait_cond(&q, cond_flag_fn, (void *)&cflag, 5); done1 = 1; }
static void w_sleep_intr(void *a) { (void)a; r1 = ax_sleep_ticks_intr(50, (uint64_t *)&rem1); done1 = 1; }

static void reset(void) { r1 = r2 = done1 = done2 = flag = cflag = 0; rem1 = 99; }

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);   /* an abort must not swallow the lines printed so far */
	prctl(PR_SET_DUMPABLE, 0);   /* ax_panic aborts: never leave a core for systemd-coredump */
	if (prctl(PR_GET_DUMPABLE) != 0) { printf("AXV-TEST FAIL waitq_real.dumpable-not-cleared\n"); return 1; }
	printf("AXV-TEST BEGIN waitq_real\n");
	ax_sched_init();
	ax_waitq_init(&q);

	/* 1 */
	reset();
	T1 = ax_thread_create("w", w_intr, 0); settle();
	CHECK("intr_waiter_blocked", T1->state == AX_THREAD_BLOCKED && !done1 && T1->waiter != NULL && !ax_waitq_empty(&q));
	ax_thread_create("s", s_intr, 0); drain(); settle();
	CHECK("intr_interrupt_returned_1", r2 == 1);
	CHECK("intr_waiter_rc", done1 && r1 == -AX_ERESTARTSYS);
	CHECK("intr_queue_empty", ax_waitq_empty(&q));
	if (fail) { printf("AXV-TEST END waitq_real pass=%d fail=%d skip=0\n", pass, fail); return 1; }   /* stale node? do not run on */
	CHECK("intr_forever_remaining_0", rem1 == 0);
	CHECK("intr_thread_exited_cleanly", stub_live_allocs() == 0);

	/* 2 */
	reset();
	ax_thread_create("p", w_pending, 0); drain(); settle();
	CHECK("entry_sigpending_rc", done1 && r1 == -AX_ERESTARTSYS && r2 == 1);

	/* 3 */
	reset();
	T1 = ax_thread_create("f", w_fatal, 0); settle();
	CHECK("fatal_blocked_with_sigpending", T1->state == AX_THREAD_BLOCKED && !done1);
	ax_thread_create("fs", s_fatal, 0); drain(); settle();
	CHECK("fatal_did_not_spin", sw_after == sw_before);
	CHECK("fatal_nonfatal_interrupt_no_effect", flag == 1);
	CHECK("fatal_interrupt_ended_it", r2 == 1 * 1 + 0 && r1 == -AX_ERESTARTSYS && done1);
	CHECK("fatal_interrupt_result_values", r2 == 1);

	/* 4 */
	reset();
	T1 = ax_thread_create("a", w_intr, 0); T2 = ax_thread_create("b", w_second, 0); settle();
	CHECK("lw_two_blocked", T1->state == AX_THREAD_BLOCKED && T2->state == AX_THREAD_BLOCKED);
	ax_thread_create("s", s_lost, 0); drain(); settle();
	CHECK("lw_queue_holds_only_second_after_interrupt", lw_q_only_second);
	CHECK("lw_second_still_blocked_after_interrupt", lw_t2_blocked_after_interrupt);
	CHECK("lw_wake_one_made_second_ready", lw_t2_ready_after_wake);
	CHECK("lw_queue_empty_after_wake_one", lw_empty_after_wake);
	CHECK("lw_interrupt_and_wake_one_ok", flag == 11);
	CHECK("lw_first_interrupted", done1 && r1 == -AX_ERESTARTSYS);
	CHECK("lw_second_woken_not_lost", done2 && r2 == 0);
	CHECK("lw_queue_empty", ax_waitq_empty(&q));
	if (fail) {   /* the queue may hold a stale node: do not run on, end cleanly (rc 1) instead of crashing */
		printf("AXV-TEST END waitq_real pass=%d fail=%d skip=0\n", pass, fail);
		return 1;
	}

	/* 4b */
	reset();
	T1 = ax_thread_create("w1", w_intr, 0); T2 = ax_thread_create("w2", w_second, 0); settle();
	CHECK("wo_two_blocked", T1->state == AX_THREAD_BLOCKED && T2->state == AX_THREAD_BLOCKED);
	ax_thread_create("wo", s_wake_once, 0); drain(); settle();
	CHECK("wo_first_wake_one_returns_1", wo_ret1 == 1);
	CHECK("wo_first_woken_in_fifo_order", wo_t1_ready);
	CHECK("wo_second_still_blocked", wo_t2_blocked);
	CHECK("wo_second_still_queued_alone", wo_q_has_second);
	if (fail) { printf("AXV-TEST END waitq_real pass=%d fail=%d skip=0\n", pass, fail); return 1; }   /* threads still blocked: do not run on */
	CHECK("wo_second_wake_one_returns_1", wo_ret2 == 1);
	CHECK("wo_queue_empty_at_end", wo_empty_end && ax_waitq_empty(&q));
	CHECK("wo_both_woken_rc_0", done1 && done2 && r1 == 0 && r2 == 0);

	/* 5 */
	reset();
	T1 = ax_thread_create("c", w_cond, 0); settle();
	CHECK("cond_blocked_while_false", T1->state == AX_THREAD_BLOCKED && !done1);
	ax_thread_create("p", s_cond, 0); drain(); settle();
	CHECK("cond_woken_true", done1 && r1 == 1);
	reset();
	ax_thread_create("p", s_cond_early, 0); settle();
	T1 = ax_thread_create("c", w_cond, 0); drain(); settle();
	CHECK("cond_true_at_entry_never_blocks", done1 && r1 == 1);

	/* 6 */
	reset(); ticks_now = 1000;
	T1 = ax_thread_create("t", w_timed, 0); settle();
	ticks_now = 1005; CHECK("timed_not_expired_early", ax_waitq_expire(ticks_now) == 0 && !done1);
	ticks_now = 1006; CHECK("timed_expired", ax_waitq_expire(ticks_now) == 1); drain(); settle();
	CHECK("timed_rc_minus1", done1 && r1 == -1 && ax_waitq_empty(&q));
	reset(); ticks_now = 2000;
	T1 = ax_thread_create("tc", w_timed_cond, 0); settle();
	ticks_now = 2010; ax_waitq_expire(ticks_now); drain(); settle();
	CHECK("cond_timeout_rc_0", done1 && r1 == 0);
	reset(); ticks_now = 3000;
	T1 = ax_thread_create("si", w_sleep_intr, 0); settle();
	ticks_now = 3010; CHECK("sleep_intr_interrupt", ax_waitq_interrupt(T1, 0) == 1); drain(); settle();
	CHECK("sleep_intr_rc_and_remaining", done1 && r1 == -AX_ERESTARTSYS && rem1 >= 39 && rem1 <= 41);
	CHECK("sleep_intr_no_stale_timed", ax_waitq_expire(1000000) == 0);

	CHECK("no_leaked_threads", (ax_sched_yield(), stub_live_allocs()) == 0);
	printf("AXV-TEST END waitq_real pass=%d fail=%d skip=0\n", pass, fail);
	return fail ? 1 : 0;
}
