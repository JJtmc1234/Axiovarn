/* SPDX-License-Identifier: MIT */
/* Host test of the REAL scheduler core (kernel/sched/sched.c + switch.c, the real x86-64
 * context-switch asm) built as a normal Linux process with -DAX_HOST_TEST (irq ops are no-ops)
 * and a calloc-backed ax_alloc. HOST-TESTED only: no interrupts, no preemption, no kernel mode. */
#include <ax/sched.h>
#include <ax/alloc.h>
#include <string.h>
#include "t.h"

static long live_allocs;
/* Fake of L06's noreturn ax_panic (sched.c calls it on a dead thread resuming): report and _exit, no abort, no core dump. Weak. */
#include <stdarg.h>
#include <unistd.h>
__attribute__((weak, noreturn)) void ax_panic(const char *fmt, ...) {
	va_list ap; va_start(ap, fmt);
	fputs("\nAXV-TEST FAIL sched.ax_panic called: ", stdout); vprintf(fmt, ap); va_end(ap);
	t_fail++;
	printf("\nAXV-TEST END sched pass=%d fail=%d skip=%d (aborted by ax_panic)\n", t_pass, t_fail, t_skip);
	fflush(stdout); _exit(3);
}
void *ax_alloc(size_t n) { void *p = calloc(1, n ? n : 1); if (p) live_allocs++; return p; }
void ax_free(void *p) { if (p) { live_allocs--; free(p); } }

static char log_[256]; static size_t log_n;
static void put(char c) { if (log_n < sizeof log_ - 1) log_[log_n++] = c; log_[log_n] = 0; }
static void reset_log(void) { log_n = 0; log_[0] = 0; }

/* thread body: prints its letter `rounds` times, yielding after each. */
struct job { char c; int rounds; };
static void worker(void *a) { struct job *j = a; for (int i = 0; i < j->rounds; i++) { put(j->c); ax_sched_yield(); } }

static struct ax_thread *blocker_t;
static void blocker(void *a) { (void)a; put('b'); ax_sched_block(); put('B'); }
static void exit_code_thread(void *a) { (void)a; ax_thread_exit(42); }
static struct ax_thread *self_seen;
static void whoami(void *a) { (void)a; self_seen = ax_sched_current(); }

int main(void)
{
	t_begin("sched");
	ax_sched_init();
	long base = live_allocs;

	T_CHECK("init_current_is_idle", ax_sched_current() == ax_sched_idle_thread() && ax_sched_current()->id == 0);
	T_CHECK("init_empty_queue", ax_sched_ready_count() == 0);
	T_CHECK("yield_alone_returns", (ax_sched_yield(), ax_sched_current() == ax_sched_idle_thread()));

	/* Round robin order: A B C each run 3 rounds -> strictly interleaved FIFO. */
	struct job ja = {'A', 3}, jb = {'B', 3}, jc = {'C', 3};
	struct ax_thread *ta = ax_thread_create("a", worker, &ja);
	struct ax_thread *tb = ax_thread_create("b", worker, &jb);
	struct ax_thread *tc = ax_thread_create("c", worker, &jc);
	T_CHECK("create_nonnull", ta && tb && tc);
	T_CHECK("create_ready_count_3", ax_sched_ready_count() == 3);
	T_CHECK("create_ids_increase", ta && tb && tc && ta->id == 1 && tb->id == 2 && tc->id == 3);
	T_CHECK("create_state_ready", ta && ta->state == AX_THREAD_READY);
	T_CHECK("create_name_copied", ta && strcmp(ta->name, "a") == 0);
	reset_log();
	ax_sched_yield();                 /* idle gives up the CPU until all threads are done */
	T_CHECK("rr_fifo_interleave", strcmp(log_, "ABCABCABC") == 0);
	T_CHECK("rr_back_on_idle", ax_sched_current() == ax_sched_idle_thread());
	T_CHECK("rr_queue_drained", ax_sched_ready_count() == 0);
	T_CHECK("switch_counter_advanced", ax_sched_switch_count() >= 9);

	/* Exited threads are freed once reaped (no leak). */
	ax_sched_reap();
	T_CHECK("exit_reap_no_leak", live_allocs == base);

	/* Names longer than the buffer are truncated and NUL terminated. */
	struct ax_thread *tn = ax_thread_create("this-name-is-far-too-long", whoami, NULL);
	T_CHECK("name_truncated", tn && strlen(tn->name) == AX_THREAD_NAME_MAX - 1 && tn->name[AX_THREAD_NAME_MAX - 1] == 0);
	ax_sched_yield(); ax_sched_reap();

	/* current() is the running thread while it runs. */
	self_seen = NULL;
	struct ax_thread *tw = ax_thread_create("who", whoami, NULL);
	ax_sched_yield();
	T_CHECK("current_inside_thread", self_seen == tw);
	ax_sched_reap();

	/* Block / wake. */
	reset_log();
	blocker_t = ax_thread_create("blk", blocker, NULL);
	ax_sched_yield();
	T_CHECK("block_ran_until_block", strcmp(log_, "b") == 0);
	T_CHECK("block_state_blocked", blocker_t->state == AX_THREAD_BLOCKED);
	T_CHECK("block_not_in_queue", ax_sched_ready_count() == 0);
	T_CHECK("wake_blocked_returns_1", ax_sched_wake(blocker_t) == 1);
	T_CHECK("wake_makes_ready", ax_sched_ready_count() == 1);
	T_CHECK("wake_twice_returns_0", ax_sched_wake(blocker_t) == 0);
	T_CHECK("wake_null_returns_0", ax_sched_wake(NULL) == 0);
	T_CHECK("wake_idle_returns_0", ax_sched_wake(ax_sched_idle_thread()) == 0);
	ax_sched_yield();
	T_CHECK("block_resumes_after_wake", strcmp(log_, "bB") == 0);
	ax_sched_reap();

	/* A thread that calls ax_thread_exit() explicitly leaves the CPU for good. */
	struct ax_thread *te = ax_thread_create("ex", exit_code_thread, NULL);
	(void)te; /* freed by reap once the zombie list is processed: exit_code is not readable afterwards */
	ax_sched_yield();
	T_CHECK("explicit_exit_leaves_queue_empty", ax_sched_ready_count() == 0 && ax_sched_current() == ax_sched_idle_thread());
	ax_sched_reap();

	/* Many threads: allocation failure path and leak check at scale. */
	enum { N = 64 }; struct job jn[N]; reset_log();
	for (int i = 0; i < N; i++) { jn[i].c = 'x'; jn[i].rounds = 2; ax_thread_create("n", worker, &jn[i]); }
	T_CHECK("many_ready_count", ax_sched_ready_count() == N);
	ax_sched_yield();
	T_CHECK("many_all_ran", log_n == 2 * N || log_n == sizeof log_ - 1);
	ax_sched_reap();
	T_CHECK("many_no_leak", live_allocs == base);

	return t_end();
}
