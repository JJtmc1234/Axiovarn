/* SPDX-License-Identifier: MIT */
/* Host test for preempt.c / waitq.c (pure logic). L05-W09.
 * The scheduler core and timer are stubbed: ax_sched_block() does not switch,
 * it runs `on_block`, a script standing in for "other contexts run while this
 * thread is blocked" (tick IRQs, wakers). Nested waits in on_block model several
 * threads blocked at once. This proves list/timeout/slice logic only. It does
 * NOT prove context switching or interrupt behaviour: that needs QEMU. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <setjmp.h>
#include <sys/prctl.h>
#include <ax/preempt.h>
#include <ax/cpu.h>

/* ---- stubs ---- */
static struct ax_thread idle_t, cur_t;
static struct ax_thread *current = &cur_t;
static size_t ready_n;
static uint64_t switches, ticks_now, yields, wakes;
static uint32_t hz = 100;
static void (*on_block)(void);
static unsigned block_calls;   /* unsigned: a counter must never be UB before the budget trips */

struct ax_thread *ax_sched_current(void) { return current; }
struct ax_thread *ax_sched_idle_thread(void) { return &idle_t; }
size_t ax_sched_ready_count(void) { return ready_n; }
uint64_t ax_sched_switch_count(void) { return switches; }
void ax_sched_yield(void) { yields++; switches++; }
/* Runaway guard: a wait that re-blocks again and again (its on_block script runs each time, so nothing ever ends
 * it) used to hang the test until the script's timeout. guarded() gives each section a block budget; when it is
 * spent the stub longjmps back and the section FAILS by name, quickly, as a CHECK. */
static jmp_buf *runaway_jmp; static int budget_left;
static void budget_tick(void) { if (runaway_jmp && --budget_left < 0) longjmp(*runaway_jmp, 1); }
/* A wake in a loop is a runaway too (e.g. ax_waitq_expire re-finishing a timed node that was never unlinked: it never
 * returns to the test, so only the stub can stop it). Wakes are charged to the same section budget. */
int ax_sched_wake(struct ax_thread *t) { wakes++; (void)t; budget_tick(); return 1; }
void ax_sched_block(void) { block_calls++; budget_tick(); if (on_block) { void (*f)(void) = on_block; f(); } }
/* Stub of W08's ax_sched_block_intr: -ERESTARTSYS at once if sig_pending (no sleep, no on_block), else sleeps
 * like block; -ERESTARTSYS if wake_intr was called on us meanwhile. The real one runs in tests/host/sched. */
static unsigned intr_wakes, intr_block_calls;
int ax_sched_block_intr(void)
{
	if (current->sig_pending) return -AX_ERESTARTSYS;
	intr_block_calls++; current->intr_hit = 0; budget_tick();
	if (on_block) { void (*f)(void) = on_block; f(); }
	int rc = current->intr_hit ? -AX_ERESTARTSYS : 0;
	current->intr_hit = 0;
	return rc;
}
int ax_sched_wake_intr(struct ax_thread *t) { intr_wakes++; t->intr_hit = 1; budget_tick(); return 1; }
uint64_t ax_ticks(void) { return ticks_now; }
uint32_t ax_timer_hz(void) { return hz; }
static void *hook_installed;
void ax_timer_set_tick_hook(struct ax_regs *(*h)(struct ax_regs *)) { hook_installed = (void *)h; }

/* ---- harness ---- */
static int pass, fail;
#define CHECK(name, cond) do { if (cond) { pass++; printf("AXV-TEST PASS preempt.%s\n", name); } \
	else { fail++; printf("AXV-TEST FAIL preempt.%s (line %d)\n", name, __LINE__); } } while (0)

static void tick(int n) { while (n--) { ticks_now++; ax_sched_tick((struct ax_regs *)0x1000); } }

static struct ax_waitq q = AX_WAITQ_INIT;
static int r_a, r_b;

static void bail_if_failed(void);
static void blk_wake_one(void) { CHECK("wake_one_sees_waiter", !ax_waitq_empty(&q)); ax_waitq_wake_one(&q); }
static void t_wake_one(void)
{
	on_block = blk_wake_one;
	uint64_t w0 = wakes;
	CHECK("wake_one_returns_0", ax_waitq_wait(&q, AX_WAIT_FOREVER) == 0);
	CHECK("wake_one_calls_sched_wake_once", wakes == w0 + 1);
	CHECK("wake_one_queue_empty_after", ax_waitq_empty(&q));
	bail_if_failed();   /* a stale node on a dead stack: the next call would walk it (ASan abort instead of a CHECK) */
	CHECK("wake_one_noop_on_empty", ax_waitq_wake_one(&q) == 0);
}

static void blk_timeout_q(void)
{
	tick(5);
	CHECK("timeout_not_early", !ax_waitq_empty(&q));
	tick(1);
}
static void t_timeout(void)
{
	ticks_now = 100; on_block = blk_timeout_q;
	CHECK("timeout_returns_minus1", ax_waitq_wait(&q, 5) == -1);
	CHECK("timeout_unlinked_from_queue", ax_waitq_empty(&q));
	CHECK("timeout_zero_nonblocking", (block_calls = 0, ax_waitq_wait(&q, 0) == -1 && block_calls == 0));
}

static void blk_woken_early(void) { ax_waitq_wake_one(&q); }
static void t_no_stale_timer(void)
{
	ticks_now = 200; on_block = blk_woken_early;
	CHECK("woken_before_timeout", ax_waitq_wait(&q, 50) == 0);
	CHECK("no_stale_timed_node", ax_waitq_expire(10000) == 0);
}

static void blk_b_all(void) { CHECK("wake_all_count", ax_waitq_wake_all(&q) == 2); }
static void blk_a_all(void) { on_block = blk_b_all; r_b = ax_waitq_wait(&q, AX_WAIT_FOREVER); }
static void t_wake_all(void)
{
	on_block = blk_a_all;
	uint64_t w0 = wakes;
	r_a = ax_waitq_wait(&q, AX_WAIT_FOREVER);
	CHECK("wake_all_calls_sched_wake_twice", wakes == w0 + 2);
	CHECK("wake_all_both_result_0", r_a == 0 && r_b == 0);
	CHECK("wake_all_queue_empty", ax_waitq_empty(&q));
}

/* A sleeps 10, B sleeps 3 (nested): B must expire first, A later. */
static int b_done, a_seen_b_done;
static void blk_b_sleep(void) { tick(4); }
static void blk_a_sleep(void)
{
	on_block = blk_b_sleep;
	ax_sleep_ticks(3); b_done = 1;
	CHECK("sleep_short_expires_first", ticks_now >= 100 + 4);
	on_block = NULL;
	tick(7);                 /* total 11: > 10+1? deadline is start+10+1 = 211 */
	a_seen_b_done = b_done;
}
static void t_sleep_order(void)
{
	ticks_now = 300; on_block = blk_a_sleep;
	ax_sleep_ticks(10);
	CHECK("sleep_long_after_short", a_seen_b_done == 1);
	CHECK("sleep_deadline_honoured", ticks_now >= 300 + 10);
}

static void blk_ms(void) { tick(3); }
static void t_sleep_ms(void)
{
	/* 15 ms at 100 Hz = 2 ticks (rounded up), deadline start+2+1 */
	ticks_now = 400; hz = 100; block_calls = 0;
	on_block = blk_ms;
	ax_sleep_ms(15);
	CHECK("sleep_ms_returns", ticks_now == 403);
	CHECK("sleep_ms_zero_at_least_one_tick", (ticks_now = 500, on_block = blk_ms, ax_sleep_ms(0), ticks_now >= 501));
}

static void t_slice(void)
{
	on_block = NULL; ready_n = 1; current = &cur_t; yields = 0; ticks_now = 600;
	ax_sched_set_slice(10); ax_preempt_init();
	CHECK("init_installs_hook", hook_installed == (void *)ax_sched_tick);
	tick(9);
	CHECK("no_yield_within_slice", yields == 0);
	tick(1);
	CHECK("yield_at_slice_end", yields == 1);
	tick(9);
	CHECK("fresh_slice_after_yield", yields == 1);
	tick(1);
	CHECK("second_yield", yields == 2);

	ready_n = 0; yields = 0; tick(50);
	CHECK("no_yield_when_alone", yields == 0);

	ready_n = 1; current = &idle_t; yields = 0; tick(1);
	CHECK("idle_yields_immediately", yields == 1);

	current = &cur_t; ready_n = 1; yields = 0; ax_preempt_init();
	ax_preempt_disable(); ax_preempt_disable();
	CHECK("preempt_count_2", ax_preempt_count() == 2);
	tick(10);
	CHECK("no_yield_while_disabled", yields == 0);
	ax_preempt_enable();
	CHECK("no_yield_while_nested", yields == 0);
	ax_preempt_enable();
	CHECK("deferred_yield_on_enable", yields == 1 && ax_preempt_count() == 0);
	ax_preempt_disable(); ax_preempt_enable();
	CHECK("no_spurious_yield", yields == 1);

	ax_sched_set_slice(0);
	CHECK("slice_zero_clamped", ax_sched_slice() == 1);
	CHECK("hook_returns_same_frame", ax_sched_tick((struct ax_regs *)0x2000) == (struct ax_regs *)0x2000);
}

/* ---- wait_ex / interrupt / cond / hook ---- */
static int cond_val, cond_calls;
static int cond_fn(void *a) { cond_calls++; return *(int *)a; }
static void blk_noop(void) { }

/* After a failure that can leave a stale node on a dead stack, running on would crash (ASan abort = core dump
 * popup risk, and it looks like a harness bug). End cleanly with rc 1 instead. */
static void bail_if_failed(void)
{
	if (!fail) return;
	printf("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail);
	exit(1);
}

static void blk_intr_it(void) { CHECK("intr_waiter_visible", current->waiter != NULL && !ax_waitq_empty(&q));
	CHECK("intr_returns_1", ax_waitq_interrupt(current, 0) == 1);
	/* immediately: a waiter that stays linked after the interrupt must fail HERE as a CHECK, not as a later crash */
	CHECK("intr_queue_empty_right_after_interrupt", ax_waitq_empty(&q) && current->waiter == NULL); }
static void t_interrupt(void)
{
	uint64_t w0 = wakes; unsigned iw0 = intr_wakes;
	on_block = blk_intr_it; uint64_t rem = 99;
	CHECK("intr_wait_rc", ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, &rem) == -AX_ERESTARTSYS);
	CHECK("intr_unlinked_queue_empty", ax_waitq_empty(&q));
	bail_if_failed();                    /* a stale node on a dead stack: stop before anything walks it */
	CHECK("intr_waiter_cleared", current->waiter == NULL);
	CHECK("intr_used_wake_intr_only", intr_wakes == iw0 + 1 && wakes == w0);
	CHECK("intr_forever_remaining_zero", rem == 0);
	CHECK("intr_no_stale_timed_node", ax_waitq_expire(1000000) == 0);

	/* a plain wait is never interrupted */
	on_block = NULL;
	CHECK("intr_not_waiting_returns_0", ax_waitq_interrupt(current, 1) == 0);
	CHECK("wake_one_after_intr_finds_nobody", ax_waitq_wake_one(&q) == 0);
}

static void blk_plain_intr(void) { CHECK("plain_wait_not_interrupted", ax_waitq_interrupt(current, 1) == 0 && !ax_waitq_empty(&q));
	ax_waitq_wake_one(&q); }
static void t_plain_not_interruptible(void)
{
	on_block = blk_plain_intr;
	CHECK("plain_wait_rc_0", ax_waitq_wait(&q, AX_WAIT_FOREVER) == 0);
	CHECK("plain_waiter_cleared", current->waiter == NULL);
}

static void t_sig_pending_at_entry(void)
{
	current->sig_pending = 1; on_block = blk_noop; block_calls = 0; intr_block_calls = 0;
	CHECK("entry_sigpending_rc", ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, NULL) == -AX_ERESTARTSYS);
	CHECK("entry_sigpending_unlinked", ax_waitq_empty(&q) && current->waiter == NULL);
	CHECK("entry_sigpending_did_not_sleep", block_calls == 0 && intr_block_calls == 0);
	CHECK("entry_sigpending_no_timed_node", ax_waitq_expire(1000000) == 0);
	ticks_now = 400;
	CHECK("entry_sigpending_timed_rc", ax_waitq_wait_ex(&q, 50, AX_WAITF_INTR, NULL) == -AX_ERESTARTSYS);
	CHECK("entry_sigpending_timed_no_node", ax_waitq_expire(1000000) == 0 && current->waiter == NULL);
	current->sig_pending = 0;
}

/* FATAL-only: a pending non-fatal signal must not end or spin the wait (it uses plain ax_sched_block). */
static int fatal_step;
static void blk_fatal(void)
{
	if (fatal_step == 0) {
		fatal_step = 1;
		CHECK("fatal_nonfatal_interrupt_ignored", ax_waitq_interrupt(current, 0) == 0 && current->waiter != NULL);
		CHECK("fatal_still_queued", !ax_waitq_empty(&q));
	} else {
		CHECK("fatal_interrupt_ends", ax_waitq_interrupt(current, 1) == 1);
	}
}
static void t_fatal(void)
{
	current->sig_pending = 1; fatal_step = 0; block_calls = 0; intr_block_calls = 0; on_block = blk_fatal;
	uint64_t w0 = wakes;
	/* the stub only returns from ax_sched_block once per call; a second call means the wait looped after wake */
	int rc = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_FATAL, NULL);
	CHECK("fatal_rc", rc == -AX_ERESTARTSYS);
	CHECK("fatal_used_plain_block", intr_block_calls == 0 && block_calls == 2);
	CHECK("fatal_used_plain_wake", wakes == w0 + 1);
	CHECK("fatal_cleaned_up", ax_waitq_empty(&q) && current->waiter == NULL);
	current->sig_pending = 0;
}

static void blk_cond_set_wake(void) { cond_val = 1; ax_waitq_wake_one(&q); }
static void blk_wake_then_true(void) { static int n; if (++n == 1) ax_waitq_wake_one(&q); else { cond_val = 1; ax_waitq_wake_one(&q); } }
static void blk_tick_timeout(void) { tick(7); }
static int ms55_waiting_at_6, ms55_waiting_at_7;
static void blk_ms55(void)
{
	tick(6);  ms55_waiting_at_6 = !ax_waitq_empty(&q);   /* N+6: must NOT have expired */
	tick(1);  ms55_waiting_at_7 = !ax_waitq_empty(&q);   /* N+7: must have expired */
}
static void t_cond(void)
{
	cond_val = 1; block_calls = 0; cond_calls = 0;
	CHECK("cond_true_at_entry", ax_waitq_wait_cond(&q, cond_fn, &cond_val, AX_WAIT_FOREVER) == 1 && block_calls == 0);
	CHECK("cond_evaluated_once_when_true_at_entry", cond_calls == 1);
	CHECK("cond_true_entry_zero_timeout", ax_waitq_wait_cond(&q, cond_fn, &cond_val, 0) == 1);
	cond_val = 0; block_calls = 0;
	CHECK("cond_false_zero_timeout", ax_waitq_wait_cond(&q, cond_fn, &cond_val, 0) == 0 && block_calls == 0);
	on_block = blk_cond_set_wake;
	CHECK("cond_true_after_wake", ax_waitq_wait_cond(&q, cond_fn, &cond_val, AX_WAIT_FOREVER) == 1);
	CHECK("cond_cleanup", ax_waitq_empty(&q) && current->waiter == NULL);
	/* spurious wake with cond still false: re-checks and sleeps again, ends when cond becomes true */
	cond_val = 0; block_calls = 0; on_block = blk_wake_then_true;
	CHECK("cond_spurious_wake_resleeps", ax_waitq_wait_cond(&q, cond_fn, &cond_val, AX_WAIT_FOREVER) == 1 && block_calls >= 2);
	/* timeout, cond false */
	cond_val = 0; ticks_now = 500; on_block = blk_tick_timeout;
	CHECK("cond_timeout_rc_0", ax_waitq_wait_cond(&q, cond_fn, &cond_val, 5) == 0);
	CHECK("cond_timeout_cleanup", ax_waitq_empty(&q) && ax_waitq_expire(1000000) == 0);
	/* cond becomes true at the same moment the timeout fires: condition wins */
	ticks_now = 600; cond_val = 0;
	{ extern void blk_true_and_timeout(void); on_block = blk_true_and_timeout; }
	CHECK("cond_true_wins_over_timeout", ax_waitq_wait_cond(&q, cond_fn, &cond_val, 5) == 1);
	/* ms API: FOREVER does not overflow and is not turned into a short timeout */
	cond_val = 1;
	CHECK("until_ms_forever_no_overflow", ax_waitq_wait_cond_ms(&q, cond_fn, &cond_val, AX_WAIT_FOREVER) == 1);
	/* ms -> ticks is rounded UP: ceil(ms*hz/1000). A non-multiple of the tick (55 ms at 100 Hz = 5.5 ticks) is what
	 * tells round-up from round-down; 50 ms (exactly 5 ticks) cannot. */
	hz = 100;
	CHECK("ms_to_ticks_55ms_is_6", ax_ms_to_ticks(55) == 6);
	CHECK("ms_to_ticks_50ms_is_5", ax_ms_to_ticks(50) == 5);
	CHECK("ms_to_ticks_1ms_is_1", ax_ms_to_ticks(1) == 1);        /* round down would make it 0 = non-blocking */
	CHECK("ms_to_ticks_11ms_is_2", ax_ms_to_ticks(11) == 2);
	CHECK("ms_to_ticks_0_is_0", ax_ms_to_ticks(0) == 0);
	CHECK("ms_to_ticks_forever", ax_ms_to_ticks(AX_WAIT_FOREVER) == AX_WAIT_FOREVER);
	hz = 1000; CHECK("ms_to_ticks_1000hz_exact", ax_ms_to_ticks(55) == 55 && ax_ms_to_ticks(1) == 1);
	hz = 250;  CHECK("ms_to_ticks_250hz_55ms_is_14", ax_ms_to_ticks(55) == 14);   /* 13.75 -> 14 */
	hz = 100;
	/* exact tick numbers: now N=700, 55 ms = 6 ticks, deadline N+6+1 = 707. Still waiting after N+6, expired at N+7. */
	cond_val = 0; ticks_now = 700; on_block = blk_ms55;
	CHECK("until_ms_timeout_rc_0", ax_waitq_wait_cond_ms(&q, cond_fn, &cond_val, 55) == 0);
	CHECK("until_ms_still_waiting_at_N_plus_6", ms55_waiting_at_6 == 1);
	CHECK("until_ms_expired_at_N_plus_7", ticks_now == 707 && ms55_waiting_at_7 == 0);
	/* 1 ms must block (>= 1 tick), not return at once */
	cond_val = 0; ticks_now = 800; block_calls = 0; on_block = blk_tick_timeout;
	CHECK("until_1ms_blocks_not_polls", ax_waitq_wait_cond_ms(&q, cond_fn, &cond_val, 1) == 0 && block_calls == 1);
	ticks_now = 12345; CHECK("now_ms", ax_now_ms() == 123450);
	hz = 1000; CHECK("now_ms_hz1000", ax_now_ms() == 12345); hz = 100;
}
void blk_true_and_timeout(void) { cond_val = 1; tick(6); }

static void blk_cond_intr(void) { cond_val = 1; ax_waitq_interrupt(current, 0); }
static void blk_cond_false_intr(void) { ax_waitq_interrupt(current, 0); }
static void t_cond_intr(void)
{
	cond_val = 0; on_block = blk_cond_false_intr;
	CHECK("cond_intr_false_rc", ax_waitq_wait_cond_ex(&q, cond_fn, &cond_val, AX_WAIT_FOREVER, AX_WAITF_INTR, NULL) == -AX_ERESTARTSYS);
	CHECK("cond_intr_cleanup", ax_waitq_empty(&q) && current->waiter == NULL);
	cond_val = 0; on_block = blk_cond_intr;
	CHECK("cond_true_wins_over_intr", ax_waitq_wait_cond_ex(&q, cond_fn, &cond_val, AX_WAIT_FOREVER, AX_WAITF_INTR, NULL) == 1);
	CHECK("cond_intr_cleanup2", ax_waitq_empty(&q) && current->waiter == NULL);
}

static void blk_rem(void) { tick(3); ax_waitq_interrupt(current, 0); }
static void t_remaining_and_sleep_intr(void)
{
	ticks_now = 800; on_block = blk_rem; uint64_t rem = 0;
	CHECK("sleep_intr_rc", ax_sleep_ticks_intr(20, &rem) == -AX_ERESTARTSYS);
	CHECK("sleep_intr_remaining", rem >= 16 && rem <= 17);   /* deadline = 800+20+1; now 803: 18-1.. */
	CHECK("sleep_intr_cleanup", current->waiter == NULL && ax_waitq_expire(1000000) == 0);
	on_block = blk_tick_timeout; rem = 5;
	CHECK("sleep_intr_full_rc", ax_sleep_ticks_intr(3, &rem) == 0);
	CHECK("sleep_intr_full_remaining_0", rem == 0);
}

/* interrupt unlinks BEFORE waking: the next wake_one must reach the second waiter */
static int r_second, second_rc_valid;
static void blk_second(void)
{
	/* we are the second waiter, the first is already blocked below us in the call chain */
	CHECK("second_two_queued", !ax_waitq_empty(&q));
	struct ax_thread *first = &idle_t; (void)first;
}
static struct ax_thread t_first_obj;
static void blk_first_intr_then_second_wake(void)
{
	/* first waiter (t_first_obj) is on the queue; interrupt it, then wake_one must hand the wakeup to the next */
	CHECK("lw_interrupt_first", ax_waitq_interrupt(&t_first_obj, 0) == 1);
	CHECK("lw_first_unlinked", t_first_obj.waiter == NULL);
	CHECK("lw_queue_holds_only_second", q.head != NULL && q.head == q.tail && q.head->thread != &t_first_obj);
	CHECK("lw_wake_one_reaches_second", ax_waitq_wake_one(&q) == 1);
	CHECK("lw_queue_empty_after_wake_one", ax_waitq_empty(&q));
}
static void blk_first_body(void)
{
	/* now run as "second waiter" blocked: swap in the second thread, queue it, and let the script above act */
	static struct ax_thread t_second_obj;
	struct ax_thread *saved = current; current = &t_second_obj; t_second_obj.id = 2;
	on_block = blk_first_intr_then_second_wake;
	r_second = ax_waitq_wait(&q, AX_WAIT_FOREVER);
	second_rc_valid = 1;
	current = saved;
}
static void t_no_lost_wakeup_after_interrupt(void)
{
	struct ax_thread *saved = current; current = &t_first_obj; t_first_obj.id = 1;
	on_block = blk_first_body;
	int rc = ax_waitq_wait_ex(&q, AX_WAIT_FOREVER, AX_WAITF_INTR, NULL);
	current = saved;
	CHECK("lw_first_rc_interrupted", rc == -AX_ERESTARTSYS);
	CHECK("lw_second_woken_rc_0", second_rc_valid && r_second == 0);
	CHECK("lw_queue_empty", ax_waitq_empty(&q));
	(void)blk_second;
}

/* user return hook: after the yield, ring-3 frames only, sig_pending only, not while preemption is off */
static struct ax_regs ufr, kfr, other;
static int hook_calls; static uint64_t hook_yields_seen, hook_ret_yields;
static struct ax_regs *ret_hook(struct ax_regs *f) { hook_calls++; hook_yields_seen = yields; return f == &ufr ? &other : f; }
static void t_user_return_hook(void)
{
	ufr.cs = 0x23; kfr.cs = 0x08;
	ax_sched_set_user_return_hook(ret_hook);
	current->sig_pending = 0; hook_calls = 0;
	CHECK("hook_not_called_without_sigpending", ax_sched_tick(&ufr) == &ufr && hook_calls == 0);
	current->sig_pending = 1;
	CHECK("hook_not_called_for_ring0_frame", ax_sched_tick(&kfr) == &kfr && hook_calls == 0);
	CHECK("hook_called_for_ring3_frame_and_frame_replaced", ax_sched_tick(&ufr) == &other && hook_calls == 1);
	ax_preempt_disable();
	CHECK("hook_not_called_while_preempt_off", ax_sched_tick(&ufr) == &ufr && hook_calls == 1);
	ax_preempt_enable();
	/* ordering: with a runnable thread and a spent slice the yield happens BEFORE the hook */
	ready_n = 1; ax_sched_set_slice(1); hook_calls = 0;
	uint64_t y0 = yields; (void)ax_sched_tick(&ufr);
	CHECK("hook_runs_after_yield", hook_calls == 1 && yields == y0 + 1 && hook_yields_seen == yields);
	ready_n = 0; ax_sched_set_slice(10);
	ax_sched_set_user_return_hook(NULL);
	hook_calls = 0; (void)ax_sched_tick(&ufr);
	CHECK("hook_cleared", hook_calls == 0);
	current->sig_pending = 0;
	(void)hook_ret_yields;
}

#define RUNAWAY_BUDGET 200
/* Run one test section under the runaway budget. Failure ends the run cleanly: the abandoned wait leaves a node on
 * a dead stack, so nothing after it may touch the queue (same reason as bail_if_failed). */
static void guarded(const char *label, void (*fn)(void))
{
	jmp_buf jb; runaway_jmp = &jb; budget_left = RUNAWAY_BUDGET;
	if (setjmp(jb) == 0) {
		fn(); runaway_jmp = NULL;
		bail_if_failed();   /* stop at the first failing section: a failed unlink leaves a stale node on a dead stack,
		                       and the next section must not walk it (ASan abort / hang instead of a clean CHECK failure) */
		return;
	}
	runaway_jmp = NULL;
	fail++;
	printf("AXV-TEST FAIL preempt.%s (a wait re-blocked more than %d times in one section: it is looping)\n", label, RUNAWAY_BUDGET);
	printf("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail);
	exit(1);
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);   /* an abort must not swallow the lines printed so far */
	prctl(PR_SET_DUMPABLE, 0);   /* if this ever aborts, do not hand a core to systemd-coredump */
	if (prctl(PR_GET_DUMPABLE) != 0) { printf("AXV-TEST FAIL preempt.dumpable-not-cleared\n"); return 1; }
	printf("AXV-TEST BEGIN preempt\n");
	/* EVERY section runs under the runaway budget: an unguarded section that loops would only end by the script's
	 * timeout (and the stub's int counters wrap first: UBSan abort). */
	guarded("wake_one", t_wake_one); guarded("timeout", t_timeout); guarded("no_stale_timer", t_no_stale_timer);
	guarded("wake_all", t_wake_all); guarded("sleep_order", t_sleep_order); guarded("sleep_ms", t_sleep_ms);
	guarded("slice", t_slice); guarded("interrupt", t_interrupt); bail_if_failed();
	guarded("plain_not_interruptible", t_plain_not_interruptible);
	guarded("sig_pending_at_entry", t_sig_pending_at_entry);
	guarded("fatal_runaway", t_fatal);
	guarded("cond_last", t_cond);                 /* cond must be tested LAST on every path, else a woken waiter sleeps again */
	guarded("cond_last_intr", t_cond_intr);
	guarded("sleep_intr_runaway", t_remaining_and_sleep_intr);
	guarded("no_lost_wakeup_after_interrupt", t_no_lost_wakeup_after_interrupt); bail_if_failed();
	guarded("user_return_hook", t_user_return_hook);
	printf("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail);
	return fail ? 1 : 0;
}
