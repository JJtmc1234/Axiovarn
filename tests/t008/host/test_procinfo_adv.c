/* SPDX-License-Identifier: MIT */
/* Independent test of ax_procinfo (native 4096) end to end: dispatcher -> W11 proc glue -> proc table.
 * Written from docs/SYSCALL-ABI.md (W01 DRAFT section) and ax/abi_types.h, before reading W11's tests.
 * REAL dispatch.c/usercopy.c/handlers.c + REAL proc.c/proc_syscall.c; fake user memory, fake mm/sched hooks.
 * HOST-TESTED only (ASan+UBSan). */
#include <ax/syscall_dispatch.h>
#include <ax/abi_types.h>
#include <ax/proc.h>
#include <ax/alloc.h>
#include <stdio.h>
#include <stdlib.h>
#include "t.h"
#include "fakeuser.h"

static long live; void *ax_alloc(size_t n) { void *p = calloc(1, n); if (p) live++; return p; } void ax_free(void *p) { if (p) { live--; free(p); } }
void *ax_kzalloc(size_t n) { return ax_alloc(n); } void ax_kfree(void *p) { ax_free(p); }
static struct ax_aspace *as_new(void) { return malloc(1); } static struct ax_aspace *as_clone(struct ax_aspace *f) { (void)f; return malloc(1); }
static void as_free(struct ax_aspace *a) { free(a); }
static void *thr_new(struct ax_proc *c, struct ax_proc *p, const struct ax_syscall_frame *f, uint64_t st) { (void)c; (void)p; (void)f; (void)st; return malloc(1); }
static void thr_exit(struct ax_proc *p) { free(p->sched); }
static struct ax_proc *cur; static struct ax_proc *curf(void) { return cur; }
static int wsleep(struct ax_proc *p) { (void)p; return 0; }
static void wake(struct ax_proc *p) { (void)p; }
static uint64_t now(void) { return 1000; }
static const struct ax_proc_ops pops = { .as_create = as_new, .as_clone = as_clone, .as_destroy = as_free, .thread_new = thr_new,
	.thread_exit = thr_exit, .current = curf, .wait_sleep = wsleep, .wake_parent = wake, .now_ns = now };

static ax_syscall_ops_t sops;
static void __attribute__((noinline)) dirty_stack(void) { volatile unsigned char b[16384]; for (unsigned i = 0; i < sizeof b; i++) b[i] = 0xAA; }
static int64_t procinfo(uint64_t after, uint64_t buf, uint64_t bytes, uint64_t flags)
{ dirty_stack(); ax_syscall_frame_t f; memset(&f, 0, sizeof f); f.nr = 4096; f.arg[0] = after; f.arg[1] = buf; f.arg[2] = bytes; f.arg[3] = flags; return ax_syscall_dispatch(&f); }

#define REC 80
static const struct ax_procinfo *rec(unsigned i) { return (const struct ax_procinfo *)(um + 0x100 + i * REC); }
static void clear(void) { memset(um, 0xCC, 0x4000); to_user_calls = 0; }
#define UB (UBASE + 0x100)

/* collect the whole listing with a buffer of `per` records per call, via the cursor protocol */
static int collect(unsigned per, uint32_t *pids, unsigned max, unsigned *calls)
{
	uint32_t after = 0; unsigned n = 0; *calls = 0;
	for (;;) {
		clear(); int64_t r = procinfo(after, UB, (uint64_t)per * REC, 0); (*calls)++;
		if (r < 0) return -1;
		if (r == 0) return (int)n;
		for (int64_t i = 0; i < r; i++) { if (n >= max) return -2; pids[n++] = rec((unsigned)i)->pid; }
		after = rec((unsigned)r - 1)->pid;
		if (*calls > 1000) return -3;
	}
}

int main(void)
{
	t_begin("procinfo_adv");
	T_CHECK("record_size_80", sizeof(struct ax_procinfo) == 80);
	struct ax_proc *init = proc_init(&pops);
	T_CHECK("init_created", init != NULL);
	if (!init) return t_end();
	cur = init;
	sops.arch_copy_from_user = fu_copy_from; sops.arch_copy_to_user = fu_copy_to; sops.procinfo = ax_proc_sys_procinfo;
	ax_syscall_init(&sops);

	/* only init exists */
	clear(); int64_t r = procinfo(0, UB, 10 * REC, 0);
	T_CHECK("only_init_count_1", r == 1);
	T_CHECK("init_record_fields", r == 1 && rec(0)->size == REC && rec(0)->pid == 1 && rec(0)->ppid == 0 && rec(0)->state == 0);
	T_CHECK("init_comm_nul_terminated", r == 1 && memchr(rec(0)->comm, 0, 16) != NULL);
	T_CHECK("nothing_written_past_count", r == 1 && ((const uint8_t *)rec(1))[0] == 0xCC && ((const uint8_t *)rec(1))[79] == 0xCC);
	T_CHECK("pad_is_zero_not_kernel_stack", r == 1 && rec(0)->__pad == 0);
	{ /* no kernel stack garbage may leak: fields the kernel does not track must be zero (stack was dirtied with 0xAA) */
	  clear(); int64_t rr = procinfo(0, UB, 1 * REC, 0);
	  T_CHECK("untracked_fields_zero_no_stack_leak", rr == 1 && rec(0)->__pad == 0 && rec(0)->utime_ns == 0 && rec(0)->stime_ns == 0 && rec(0)->rss_bytes == 0); }

	/* build a tree: pids 2..9 children of init, pid 10/11 grandchildren (children of 3) */
	int pid[12] = { 0 };
	for (int i = 2; i <= 9; i++) pid[i] = proc_clone(init, 0);
	cur = proc_find(3); pid[10] = proc_clone(cur, 0); pid[11] = proc_clone(cur, 0); cur = init;
	T_CHECK("clone_pids_ascending_2_to_11", pid[2] == 2 && pid[9] == 9 && pid[10] == 10 && pid[11] == 11);

	uint32_t pids[64]; unsigned calls;
	int n = collect(64, pids, 64, &calls);
	T_CHECK("list_all_one_call_count", n == 11 && calls == 2);   /* 1 call with 11 records + 1 terminating call */
	int asc = 1; for (int i = 1; i < n; i++) if (pids[i] <= pids[i - 1]) asc = 0;
	T_CHECK("list_strictly_ascending", asc);
	int exact = n == 11; for (int i = 0; exact && i < 11; i++) if (pids[i] != (uint32_t)(i + 1)) exact = 0;
	T_CHECK("list_pids_exactly_1_to_11", exact);

	/* cursor stepping must give the identical result for every page size, no repeats, no gaps */
	int same = 1; for (unsigned per = 1; per <= 12; per++) { uint32_t q[64]; unsigned c; int m = collect(per, q, 64, &c);
		if (m != 11 || memcmp(q, pids, 11 * 4)) { same = 0; printf("# page size %u gave %d records\n", per, m); } }
	T_CHECK("cursor_paging_same_for_all_page_sizes", same);

	/* record content */
	clear(); r = procinfo(9, UB, 4 * REC, 0);
	T_CHECK("after_9_returns_10_and_11", r == 2 && rec(0)->pid == 10 && rec(1)->pid == 11);
	T_CHECK("grandchild_ppid_is_3", r == 2 && rec(0)->ppid == 3 && rec(1)->ppid == 3);
	T_CHECK("record_size_field_each", r == 2 && rec(0)->size == REC && rec(1)->size == REC);
	clear(); r = procinfo(0, UB, 2 * REC, 0);
	T_CHECK("child_ppid_is_1", r == 2 && rec(1)->pid == 2 && rec(1)->ppid == 1);
	T_CHECK("start_ns_from_clock_hook", r == 2 && rec(1)->start_ns == 1000);
	clear(); r = procinfo(11, UB, 4 * REC, 0);
	T_CHECK("after_last_pid_returns_0_writes_nothing", r == 0 && ((const uint8_t *)rec(0))[0] == 0xCC);
	clear(); r = procinfo(0xFFFFFFFFu, UB, 4 * REC, 0);
	T_CHECK("after_u32_max_returns_0", r == 0);
	clear(); r = procinfo(0xFFFFFFFFFFFFFFFFULL, UB, 4 * REC, 0);
	T_CHECK("after_over_u32_einval", r == -AX_EINVAL);
	clear(); r = procinfo(1, UB, 3 * REC, 0);
	T_CHECK("cursor_is_strictly_greater_pid", r == 3 && rec(0)->pid == 2);

	/* buffer size rules */
	clear(); r = procinfo(0, UB, REC - 1, 0);
	T_CHECK("buffer_79_bytes_einval", r == -AX_EINVAL && ((const uint8_t *)rec(0))[0] == 0xCC);
	clear(); r = procinfo(0, UB, 0, 0);
	T_CHECK("buffer_0_bytes_einval", r == -AX_EINVAL);
	clear(); r = procinfo(0, UB, REC, 0);
	T_CHECK("buffer_exactly_one_record", r == 1 && rec(0)->pid == 1 && ((const uint8_t *)rec(1))[0] == 0xCC);
	clear(); r = procinfo(0, UB, 2 * REC + 79, 0);
	T_CHECK("buffer_two_and_a_bit_gives_two_whole_records", r == 2 && ((const uint8_t *)rec(2))[0] == 0xCC && ((const uint8_t *)rec(2))[78] == 0xCC);
	clear(); r = procinfo(0, UB, 100000 > USIZE - 0x200 ? USIZE - 0x200 : 100000, 0);
	T_CHECK("large_buffer_returns_all_11", r == 11);
	clear(); r = procinfo(0, UB, 5 * REC, 1);
	T_CHECK("flags_nonzero_einval_nothing_written", r == -AX_EINVAL && ((const uint8_t *)rec(0))[0] == 0xCC);
	clear(); r = procinfo(0, UB, 5 * REC, 0x8000000000000000ULL);
	T_CHECK("flags_high_bit_einval", r == -AX_EINVAL);

	/* EFAULT before write */
	clear(); r = procinfo(0, AX_USER_TOP - 40, 5 * REC, 0);
	T_CHECK("efault_range_past_top_nothing_written", r == -AX_EFAULT && to_user_calls == 0);
	clear(); r = procinfo(0, 0xFFFF800000000000ULL, 5 * REC, 0);
	T_CHECK("efault_kernel_pointer_nothing_written", r == -AX_EFAULT && to_user_calls == 0);
	clear(); r = procinfo(0, 0xFFFFFFFFFFFFFFF0ULL, 5 * REC, 0);
	T_CHECK("efault_wrapping_range_nothing_written", r == -AX_EFAULT && to_user_calls == 0);
	clear(); r = procinfo(0, UB, 0xFFFFFFFFFFFFFFFFULL, 0);
	T_CHECK("efault_len_2^64_nothing_written", r == -AX_EFAULT && to_user_calls == 0);
	clear(); r = procinfo(0, UBASE + USIZE + 0x1000, 5 * REC, 0);
	T_CHECK("efault_valid_range_unmapped_nothing_written", r == -AX_EFAULT);
	/* buffer starts mapped, ends in unmapped page: spec says EFAULT unless wholly writable and NOTHING copied */
	clear(); { uint64_t b = UBASE + USIZE - REC; r = procinfo(0, b, 3 * REC, 0);
	  int touched = 0; for (unsigned i = 0; i < REC; i++) if (um[USIZE - REC + i] != 0xCC && um[USIZE - REC + i] != 0) touched = 1;
	  printf("# info: straddling buffer (1 mapped record + 2 unmapped) returned %lld, mapped part written=%d\n", (long long)r, touched);
	  T_CHECK("efault_partially_mapped_buffer_returns_efault", r == -AX_EFAULT);
	  /* RULING (W01, via L05): the range is checked first; a fault after that may leave a partial write. So no assertion on `touched`. */
	  (void)touched; }

	/* zombies and reaping */
	cur = proc_find(5); proc_exit(cur, 3); cur = init;          /* pid 5 -> zombie */
	clear(); r = procinfo(4, UB, 2 * REC, 0);
	int zombie_listed = r == 2 && rec(0)->pid == 5;
	printf("# info: zombie pid 5 listed=%d state=%u\n", zombie_listed, zombie_listed ? rec(0)->state : 99);
	T_CHECK("zombie_included_in_listing", zombie_listed);
	T_CHECK("zombie_state_is_3", zombie_listed && rec(0)->state == 3);
	T_CHECK("zombie_rss_and_threads_zero", zombie_listed && rec(0)->rss_bytes == 0 && rec(0)->nthreads == 0);
	T_CHECK("zombie_ppid_still_parent", zombie_listed && rec(0)->ppid == 1);
	/* reap it: pid disappears */
	{ int st = 0; int w = proc_wait4(init, 5, &st, 0); T_CHECK("zombie_reaped_by_wait4", w == 5 && st == (3 << 8)); }
	n = collect(4, pids, 64, &calls);
	int gone = 1; for (int i = 0; i < n; i++) if (pids[i] == 5) gone = 0;
	T_CHECK("reaped_pid_not_listed", n == 10 && gone);
	/* exit of a parent: children reparent to init, ppid reflects it */
	cur = proc_find(3); proc_exit(cur, 0); cur = init;
	clear(); r = procinfo(9, UB, 4 * REC, 0);
	T_CHECK("orphans_reparented_to_init_ppid_1", r == 2 && rec(0)->pid == 10 && rec(0)->ppid == 1 && rec(1)->ppid == 1);
	/* long comm truncated and terminated */
	{ struct ax_proc *p = proc_find(7); proc_set_comm(p, "/usr/bin/a-very-long-program-name-over-fifteen");
	  clear(); r = procinfo(6, UB, REC, 0);
	  T_CHECK("comm_basename_truncated_to_15_nul", r == 1 && rec(0)->pid == 7 && rec(0)->comm[15] == 0 && strncmp(rec(0)->comm, "a-very-long-pro", 15) == 0); }
	/* pid reuse never repeats within one iteration: ascending already proved; leak check */
	proc_shutdown();
	T_CHECK("no_leaks_after_shutdown", live == 0);
	return t_end();
}
