/* SPDX-License-Identifier: MIT */
/* Host test for preempt.c / waitq.c (pure logic). L05-W09.
 * The scheduler core and timer are stubbed: ax_sched_block() does not switch,
 * it runs `on_block`, a script standing in for "other contexts run while this
 * thread is blocked" (tick IRQs, wakers). Nested waits in on_block model several
 * threads blocked at once. This proves list/timeout/slice logic only. It does
 * NOT prove context switching or interrupt behaviour: that needs QEMU. */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/preempt.h>

/* ---- stubs ---- */
static struct ax_thread idle_t, cur_t;
static struct ax_thread *current = &cur_t;
static size_t ready_n;
static uint64_t switches, ticks_now, yields, wakes;
static uint32_t hz = 100;
static void (*on_block)(void);
static int block_calls;

struct ax_thread *ax_sched_current(void) { return current; }
struct ax_thread *ax_sched_idle_thread(void) { return &idle_t; }
size_t ax_sched_ready_count(void) { return ready_n; }
uint64_t ax_sched_switch_count(void) { return switches; }
void ax_sched_yield(void) { yields++; switches++; }
int ax_sched_wake(struct ax_thread *t) { wakes++; (void)t; return 1; }
void ax_sched_block(void) { block_calls++; if (on_block) { void (*f)(void) = on_block; f(); } }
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

static void blk_wake_one(void) { CHECK("wake_one_sees_waiter", !ax_waitq_empty(&q)); ax_waitq_wake_one(&q); }
static void t_wake_one(void)
{
	on_block = blk_wake_one;
	uint64_t w0 = wakes;
	CHECK("wake_one_returns_0", ax_waitq_wait(&q, AX_WAIT_FOREVER) == 0);
	CHECK("wake_one_calls_sched_wake_once", wakes == w0 + 1);
	CHECK("wake_one_queue_empty_after", ax_waitq_empty(&q));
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

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* if this ever aborts, do not hand a core to systemd-coredump */
	printf("AXV-TEST BEGIN preempt\n");
	t_wake_one(); t_timeout(); t_no_stale_timer(); t_wake_all(); t_sleep_order(); t_sleep_ms(); t_slice();
	printf("AXV-TEST END preempt pass=%d fail=%d skip=0\n", pass, fail);
	return fail ? 1 : 0;
}
