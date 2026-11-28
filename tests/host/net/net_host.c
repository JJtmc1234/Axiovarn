/* SPDX-License-Identifier: MIT */
/* net_host.c - host stubs for the socket layer tests (T033, S0, L10-W02). HOST-MODEL. See net_host.h. */
#include "net_host.h"
#include <stdarg.h>
#include <stdlib.h>
#include <unistd.h>
#include <ax/syscall.h>   /* AX_EINTR, AX_EFAULT */

struct net_t net_t;
int ax_net_host_irq_enabled = 1, ax_net_host_lock_depth, ax_net_host_lock_calls;
static int allocs_live, waits, wakes, copies, fault_at;
static long alloc_fail_at = -1, alloc_calls;
static int (*wait_hook)(void *);

void net_host_fail_after(long n) { alloc_fail_at = n; alloc_calls = 0; }
void *ax_alloc(size_t n)
{
	alloc_calls++;
	if (alloc_fail_at > 0 && alloc_calls == alloc_fail_at) return NULL;   /* only the n-th call */
	void *p = calloc(1, n ? n : 1);
	if (p) allocs_live++;
	return p;
}
uint64_t ax_time_now(void) { return NET_HOST_NOW; }
void ax_free(void *p) { if (p) { allocs_live--; free(p); } }
int net_host_allocs_live(void) { return allocs_live; }
void ax_log(int level, const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "ax_log[%d]: ", level); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }
void ax_panic(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); fputs("ax_panic: ", stderr); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr);
	fflush(stdout); fflush(stderr);
	_exit(70);   /* never abort(): SIGABRT would dump core */
}
int ax_wait_until(void *chan, net_wait_cond_fn cond, void *arg)
{
	for (int i = 0; i < 100; i++) {
		if (!cond || cond(arg)) return 0;
		waits++;
		if (!wait_hook || wait_hook(chan) != 0) return -AX_EINTR;
	}
	return cond && cond(arg) ? 0 : -AX_EINTR;
}
void ax_wake(void *chan) { (void)chan; wakes++; }
void net_host_wait_hook(int (*fn)(void *chan)) { wait_hook = fn; }
int net_host_wait_count(void) { return waits; }
int net_host_wake_count(void) { return wakes; }
void net_host_reset(void)
{
	waits = wakes = copies = fault_at = 0; wait_hook = NULL; alloc_fail_at = -1; alloc_calls = 0;
	ax_net_host_irq_enabled = 1; ax_net_host_lock_depth = 0; ax_net_host_lock_calls = 0;
}
void net_host_fault_after(int n) { fault_at = n; copies = 0; }
static int copy_gate(void) { copies++; return fault_at && copies >= fault_at ? -AX_EFAULT : 0; }
int net_host_copy_from_user(void *dst, const void *usrc, size_t n)
{
	int r = copy_gate();
	if (r) return r;
	__builtin_memcpy(dst, usrc, n);
	return 0;
}
int net_host_copy_to_user(void *udst, const void *src, size_t n)
{
	int r = copy_gate();
	if (r) return r;
	__builtin_memcpy(udst, src, n);
	return 0;
}
int net_host_copy_count(void) { return copies; }
