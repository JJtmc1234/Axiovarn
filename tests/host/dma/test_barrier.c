/* SPDX-License-Identifier: MIT */
/* Host check for kernel/include/ax/barrier.h: every macro is usable as a
 * statement, in an if/else without braces, and in a function body; the
 * program runs the barriers (so mfence/lfence/sfence must be legal on this
 * CPU) and does a small producer/consumer ordering smoke test. */
#include <ax/barrier.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/prctl.h>

static volatile int data, flag;
static volatile int bad;

static void *producer(void *a)
{
	(void)a;
	for (int i = 1; i <= 200000; i++) {
		data = i;
		ax_wmb();
		flag = i;
	}
	return 0;
}

static void *consumer(void *a)
{
	(void)a;
	int last = 0;
	while (last < 200000) {
		int f = flag;
		ax_rmb();
		if (data < f)	/* data must be at least as new as flag */
			bad++;
		last = f;
	}
	return 0;
}

int main(void)
{
	struct rlimit nocore = { 0, 0 };
	int x = 0;
	setrlimit(RLIMIT_CORE, &nocore);
	prctl(PR_SET_DUMPABLE, 0);
	ax_barrier();
	ax_mb();
	ax_rmb();
	ax_wmb();
	if (x)
		ax_mb();
	else
		ax_wmb();
	pthread_t p, c;
	pthread_create(&p, 0, producer, 0);
	pthread_create(&c, 0, consumer, 0);
	pthread_join(p, 0);
	pthread_join(c, 0);
	if (bad) {
		printf("FAIL: %d ordering violations\n", bad);
		return 1;
	}
	printf("PASS: barrier.h\n");
	return 0;
}
