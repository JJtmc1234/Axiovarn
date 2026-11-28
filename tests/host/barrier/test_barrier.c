/* SPDX-License-Identifier: MIT */
/* Compile and run check for kernel/include/ax/barrier.h (L11-W04). Host-tested only.
 * Checks the four primitives exist, are usable as statements in any context, and
 * do not change program values. Instruction selection is checked by run.sh via objdump. */
#include <stdio.h>
#include "../nocore.h"
#include <ax/barrier.h>

static volatile int flag, data;

static void producer(void) { data = 42; ax_wmb(); flag = 1; }
static int consumer(void) { while (!flag) ax_barrier(); ax_rmb(); return data; }

int main(void)
{
	ax_test_nocore();
	int ok;
	if (1) ax_mb(); else ax_barrier();   /* must be a single statement (dangling-else safe) */
	producer();
	ok = consumer() == 42;
	ax_mb(); ax_rmb(); ax_wmb(); ax_barrier();
	puts(ok ? "barrier: all passed" : "barrier: FAIL");
	return ok ? 0 : 1;
}
