/* SPDX-License-Identifier: MIT */
/* Host test: the synthetic clock (no TSC frequency known) must not lose updates when two threads
 * call ax_refclk_ns() / ax_refclk_delay_us() concurrently. Host-tested, not QEMU-verified.
 * soft_ns advances by exactly 1000 per ax_refclk_ns() call and by 1000*us per delay, so after
 * 2*N calls the next call returns exactly (2*N + 1) * 1000. With non-atomic updates (the control
 * build made by clock.mk) lost updates make the total smaller and this test FAILS. */
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <ax/refclk.h>
#include <ax/log.h>
#include "../nocore.h"
#include "fake_hw.h"

void ax_clock_reset_for_test(void);
void ax_log(int level, const char *fmt, ...) { (void)level; (void)fmt; }
void ax_panic(const char *fmt, ...) { (void)fmt; __builtin_trap(); }

#define N 2000000
static pthread_barrier_t bar;
static void *worker(void *arg)
{
	(void)arg;
	pthread_barrier_wait(&bar);
	for (int i = 0; i < N; i++)
		(void)ax_refclk_ns();
	return 0;
}

int main(void)
{
	pthread_t t1, t2;
	int fail = 0;
	printf("AXV-TEST BEGIN refclk_soft\n");
	fake_hw_reset(); ax_clock_reset_for_test();
	pthread_barrier_init(&bar, 0, 2);
	pthread_create(&t1, 0, worker, 0);
	pthread_create(&t2, 0, worker, 0);
	pthread_join(t1, 0);
	pthread_join(t2, 0);
	uint64_t last = ax_refclk_ns();
	uint64_t want = (2ull * N + 1) * 1000u;
	if (last == want) printf("AXV-TEST PASS refclk_soft.two_threads_exact_total\n");
	else { fail++; printf("AXV-TEST FAIL refclk_soft.two_threads_exact_total\n");
	       fprintf(stderr, "  got %llu want %llu (lost %llu steps)\n", (unsigned long long)last,
	               (unsigned long long)want, (unsigned long long)((want - last) / 1000)); }
	printf("AXV-TEST END refclk_soft pass=%d fail=%d skip=0\n", fail ? 0 : 1, fail);
	return fail != 0;
}
