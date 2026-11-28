/* SPDX-License-Identifier: MIT */
/* net_host.h - host harness for the socket layer tests (T033, S0, L10-W02). HOST-MODEL: these tests run kernel/net code
 * on the host against stubs; they say nothing about the kernel image or about QEMU.
 *
 * Safety (Archie's rules): includes ../nocore.h FIRST so every binary is non-dumpable before main; ax_panic prints and
 * _exit(70), never abort() (SIGABRT dumps core); no test raises SEGV/ABRT/BUS/FPE/ILL; bad user pointers are modelled by
 * a fault switch, never by dereferencing a bad address. Output lines are AXV-TEST like tests/host/axtest.h. */
#ifndef NET_HOST_H
#define NET_HOST_H
#include "../nocore.h"   /* constructor(101): non-dumpable + RLIMIT_CORE 0 before main, verified, exit 70 otherwise */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define AX_HOST_TEST_ONLY_CHECK 1

/* ---- test runner (own copy: tests/host/axtest.h declares a global shared with tests/host/main.c) ---- */
struct net_t { const char *suite; int pass, fail, skip; };
extern struct net_t net_t;
#define NET_BEGIN(name) do { net_t.suite = (name); net_t.pass = net_t.fail = net_t.skip = 0; \
	printf("AXV-TEST BEGIN %s\n", net_t.suite); } while (0)
#define NET_END() do { printf("AXV-TEST END %s pass=%d fail=%d skip=%d\n", net_t.suite, net_t.pass, net_t.fail, net_t.skip); \
	fflush(stdout); } while (0)
#define NET_SKIP(c) do { net_t.skip++; printf("AXV-TEST SKIP %s.%s\n", net_t.suite, (c)); } while (0)
#define NET_CHECK(c, cond) do { \
	if (cond) { net_t.pass++; printf("AXV-TEST PASS %s.%s\n", net_t.suite, (c)); } \
	else { net_t.fail++; printf("AXV-TEST FAIL %s.%s\n", net_t.suite, (c)); \
	       fprintf(stderr, "  %s:%d: failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define NET_EQ(c, a, b) NET_CHECK(c, (long long)(a) == (long long)(b))

/* ---- stubs the kernel code binds to (names as in kernel/mm/heap.c, kernel/core/panic.c, kernel/sched/wait_bind.c) ---- */
void *ax_alloc(size_t n);                    /* calloc; counted; NULL when net_host_fail_after() says so */
void net_host_fail_after(long n);            /* exactly the n-th (1-based) ax_alloc from now returns NULL; -1 = never (default) */
uint64_t ax_time_now(void);                  /* constant NET_HOST_NOW (what the VFS sources need) */
#define NET_HOST_NOW 1000000ULL
void ax_free(void *p);                       /* free; counted */
int net_host_allocs_live(void);              /* ax_alloc minus ax_free so far: a leak check */
void ax_log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));   /* matches ax/log.h; stderr */
void ax_panic(const char *fmt, ...);         /* prints, then _exit(70): never abort() */

/* ax_wait_until(chan, cond, arg): 0 if cond is (already) true. Otherwise it counts a wait and calls the hook with chan:
 * hook returns 0 -> re-check cond (loop, at most 100 waits, then -AX_EINTR); hook returns nonzero, or no hook -> -AX_EINTR.
 * The hook is where a test plays "the other thread" (changes state, calls ax_wake). */
typedef int (*net_wait_cond_fn)(void *arg);
int ax_wait_until(void *chan, net_wait_cond_fn cond, void *arg);
void ax_wake(void *chan);
void net_host_wait_hook(int (*fn)(void *chan));   /* NULL clears it */
int net_host_wait_count(void);
int net_host_wake_count(void);
void net_host_reset(void);                   /* counters, hook, irq model, user-copy fault switch */

/* ---- user-copy model: no real bad pointers. A test sets the fault switch; the stub then reports -AX_EFAULT. ---- */
void net_host_fault_after(int n_copies);     /* the n-th (1-based) copy from now on fails; 0 clears */
int net_host_copy_from_user(void *dst, const void *usrc, size_t n);   /* 0 or -AX_EFAULT */
int net_host_copy_to_user(void *udst, const void *src, size_t n);
int net_host_copy_count(void);

/* ---- interrupt model used by ax_net_lock.h under -DAX_HOST_TEST ---- */
extern int ax_net_host_irq_enabled, ax_net_host_lock_depth, ax_net_host_lock_calls;

/* fd-table helpers (net_host_fd.c; need the kernel/fs/vfs sources linked, -Ikernel/fs/include). A table made here has the owner id
 * set; fill() occupies slots with placeholder files so tests can exhaust the table; free it with ax_fdtable_free(). */
struct ax_fdtable;
struct ax_fdtable *net_host_fdtable_new(uint64_t owner);
int net_host_fdtable_fill(struct ax_fdtable *t, int n);   /* total slots in use afterwards, -1 on alloc failure */
int net_host_fdtable_used(const struct ax_fdtable *t);
#endif
