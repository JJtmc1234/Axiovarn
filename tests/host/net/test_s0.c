/* SPDX-License-Identifier: MIT */
/* test_s0.c - S0 host tests of the socket layer shared headers (T033, L10-W02). HOST-MODEL. */
#define _GNU_SOURCE
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ax/syscall.h>
#include <stdlib.h>
#include "net_host.h"
#include "ax_net_limits.h"
#include "ax_net_lock.h"
#include "ax_net_compat.h"
#include <axfs/vfs.h>
#include <ax/log.h>   /* must coexist with the harness ax_log declaration (conflicting-types regression) */

int compat_host_run(void);

static int is_nodump(void)
{
	struct rlimit rl = { 1, 1 };
	return prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0 && getrlimit(RLIMIT_CORE, &rl) == 0 && rl.rlim_cur == 0;
}

static int limits_ok(long per_proc, long global, long scm, long fd_max)
{
	return scm <= per_proc && per_proc <= global && scm <= fd_max && per_proc > 0;
}

static void test_nocore(void)
{
	NET_CHECK("nocore_binary_is_nondumpable_at_main", is_nodump());
	/* negative control: a child that makes itself dumpable again must be seen as dumpable by the same check
	 * (so the check can fail). The child only calls prctl/_exit: no fault, no signal, no core. */
	pid_t p = fork();
	if (p == 0) { prctl(PR_SET_DUMPABLE, 1, 0, 0, 0); _exit(is_nodump() ? 1 : 0); }
	int st = -1;
	if (p > 0) waitpid(p, &st, 0);
	NET_CHECK("nocore.neg_check_detects_dumpable", p > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

static void test_lock(void)
{
	struct ax_net_lock a = AX_NET_LOCK_INIT, b = AX_NET_LOCK_INIT;
	uint64_t f1, f2;
	net_host_reset();
	NET_EQ("lock_starts_enabled", ax_net_host_irq_enabled, 1);
	ax_net_lock_irqsave(&a, &f1);
	NET_EQ("lock_disables", ax_net_host_irq_enabled, 0);
	ax_net_lock_irqsave(&b, &f2);
	ax_net_unlock_irqrestore(&b, f2);
	NET_EQ("lock_nest_inner_unlock_stays_disabled", ax_net_host_irq_enabled, 0);
	ax_net_unlock_irqrestore(&a, f1);
	NET_EQ("lock_nest_outer_unlock_restores", ax_net_host_irq_enabled, 1);
	NET_EQ("lock_depth_balanced", ax_net_host_lock_depth, 0);
	NET_EQ("lock_hook_actually_ran_twice", ax_net_host_lock_calls, 2);
	/* restores the state it SAW: a lock taken while already disabled leaves it disabled */
	net_host_reset(); ax_net_host_irq_enabled = 0;
	ax_net_lock_irqsave(&a, &f1); ax_net_unlock_irqrestore(&a, f1);
	NET_EQ("lock_restores_saved_not_enabled", ax_net_host_irq_enabled, 0);
	/* negative control: unlocking in the WRONG order leaves interrupts enabled too early, so the "inner stays disabled"
	 * check above would fail on it */
	net_host_reset();
	ax_net_lock_irqsave(&a, &f1); ax_net_lock_irqsave(&b, &f2);
	ax_net_unlock_irqrestore(&a, f1);            /* wrong order: outer first */
	NET_CHECK("lock.neg_wrong_order_is_detectable", ax_net_host_irq_enabled == 1);
	ax_net_unlock_irqrestore(&b, f2);
	net_host_reset();
}

static void test_limits(void)
{
	NET_CHECK("limits_relations", limits_ok(AX_NET_INFLIGHT_PER_PROC, AX_NET_INFLIGHT_GLOBAL, AX_SCM_MAX_FD, 256));
	NET_CHECK("limits.neg_per_proc_above_global_rejected", !limits_ok(9000, AX_NET_INFLIGHT_GLOBAL, AX_SCM_MAX_FD, 256));
	NET_CHECK("limits.neg_scm_above_fd_max_rejected", !limits_ok(AX_NET_INFLIGHT_PER_PROC, AX_NET_INFLIGHT_GLOBAL, 300, 256));
	NET_EQ("limits_scm_max_fd_is_linux_253", AX_SCM_MAX_FD, 253);
	NET_CHECK("limits_dgram_queue_sane", AX_NET_DGRAM_MAX_MSGS > 0 && AX_NET_DGRAM_MAX_BYTES >= 65536);
	NET_CHECK("limits_io_cap_covers_dgram_and_stream", AX_NET_IO_MAX >= AX_NET_STREAM_BUF && AX_NET_IO_MAX >= AX_NET_DGRAM_MAX_BYTES);
	NET_CHECK("limits_cmsg_cap_holds_max_fds", AX_NET_CMSG_MAX >= (int)AX_CMSG_SPACE(4 * AX_SCM_MAX_FD));
	NET_CHECK("limits_owner_table_and_drain_positive", AX_NET_OWNERS_MAX > 0 && AX_NET_DRAIN_MAX > 0);
}

static int g_flag;
static int cond_flag(void *a) { (void)a; return g_flag; }
static int hook_sets(void *c) { (void)c; g_flag = 1; return 0; }
static int hook_fails(void *c) { (void)c; return 1; }
static void test_fdtable(void)
{
	net_host_reset();
	ax_fdtable *t = net_host_fdtable_new(0x1234);
	NET_CHECK("fdtable_new_ok", t != NULL);
	NET_EQ("fdtable_owner_set", (long)ax_fdtable_owner(t), 0x1234);
	NET_EQ("fdtable_starts_empty", net_host_fdtable_used(t), 0);
	NET_EQ("fdtable_fill_10", net_host_fdtable_fill(t, 10), 10);
	NET_EQ("fdtable_fill_is_idempotent", net_host_fdtable_fill(t, 10), 10);
	NET_EQ("fdtable_fill_to_max", net_host_fdtable_fill(t, AX_FD_MAX), AX_FD_MAX);
	NET_EQ("fdtable_full_dup_is_emfile", ax_fd_dup(t, 0), -AX_EMFILE);
	NET_EQ("fdtable_close_one_ok", ax_fd_close(t, 7), 0);
	NET_EQ("fdtable_close_frees_a_slot", net_host_fdtable_used(t), AX_FD_MAX - 1);
	NET_EQ("fdtable_dup_takes_lowest_free", ax_fd_dup(t, 0), 7);
	/* alloc failure inside fill is reported, not a crash */
	ax_fdtable *u = net_host_fdtable_new(1);
	net_host_fail_after(3);
	NET_EQ("fdtable_fill_alloc_failure_reported", net_host_fdtable_fill(u, 10), -1);
	net_host_fail_after(-1);
	ax_fdtable_free(u);
	ax_fdtable_free(t);
	NET_EQ("fdtable_no_leaks_after_free", net_host_allocs_live(), 0);
	void *leak = ax_alloc(8);
	NET_CHECK("fdtable.neg_leak_counter_sees_a_leak", net_host_allocs_live() == 1);
	ax_free(leak);
	net_host_reset();
}

static void test_harness(void)
{
	net_host_reset();
	void *p = ax_alloc(16);
	NET_EQ("harness_alloc_counted", net_host_allocs_live(), 1);
	ax_free(p);
	NET_EQ("harness_free_counted", net_host_allocs_live(), 0);
	NET_EQ("harness_wait_true_cond_no_sleep", ax_wait_until(NULL, NULL, NULL), 0);
	net_host_fault_after(2);
	char a[4] = "abc", b[4];
	NET_EQ("harness_copy_1_ok", net_host_copy_from_user(b, a, 4), 0);
	NET_EQ("harness_copy_2_faults_by_switch", net_host_copy_to_user(b, a, 4), -AX_EFAULT);
	net_host_fault_after(0);
	/* wait hook contract (W01's): hook 0 -> re-check; hook nonzero or none -> -AX_EINTR */
	g_flag = 0; net_host_reset(); net_host_wait_hook(hook_sets);
	NET_EQ("harness_wait_hook_makes_cond_true", ax_wait_until(NULL, cond_flag, NULL), 0);
	NET_EQ("harness_wait_counted_once", net_host_wait_count(), 1);
	g_flag = 0; net_host_reset(); net_host_wait_hook(hook_fails);
	NET_EQ("harness_wait_hook_nonzero_is_eintr", ax_wait_until(NULL, cond_flag, NULL), -AX_EINTR);
	NET_EQ("harness_wait_hook_nonzero_stops_at_first_wait", net_host_wait_count(), 1);
	g_flag = 0; net_host_reset();
	NET_EQ("harness_wait_no_hook_is_eintr", ax_wait_until(NULL, cond_flag, NULL), -AX_EINTR);
	g_flag = 1; net_host_reset();
	NET_EQ("harness.neg_true_cond_never_waits", (ax_wait_until(NULL, cond_flag, NULL), net_host_wait_count()), 0);
	ax_wake(NULL); ax_wake(NULL);
	NET_EQ("harness_wake_counted", net_host_wake_count(), 2);
	/* alloc failure injection */
	net_host_reset(); net_host_fail_after(2);
	void *a1 = ax_alloc(8), *a2 = ax_alloc(8), *a3 = ax_alloc(8);
	NET_CHECK("harness_fail_after_2nd_alloc_returns_null", a1 && !a2 && a3);
	NET_EQ("harness_failed_alloc_not_counted_live", net_host_allocs_live(), 2);
	ax_free(a1); ax_free(a2); ax_free(a3); ax_free(NULL);   /* a2 is NULL in the base run */
	NET_EQ("harness_allocs_back_to_zero", net_host_allocs_live(), 0);
	net_host_fail_after(-1);
	void *a4 = ax_alloc(8);
	NET_CHECK("harness.neg_fail_after_minus1_never_fails", a4 != NULL);
	ax_free(a4);
	net_host_reset(); g_flag = 0; net_host_wait_hook(hook_fails); ax_wait_until(NULL, cond_flag, NULL);
	NET_EQ("harness_time_now_constant_after_waits", ax_time_now(), NET_HOST_NOW);
	net_host_reset();
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);   /* results survive an ASan leak exit when stdout is a pipe */
	NET_BEGIN("net_s0");
	test_nocore();
	test_lock();
	test_limits();
	test_harness();
	test_fdtable();
	compat_host_run();
	NET_END();
	return net_t.fail ? 1 : 0;
}
