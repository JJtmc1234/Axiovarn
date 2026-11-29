/* SPDX-License-Identifier: GPL-3.0-only */
/* clone(2) flag constants against the host's <linux/sched.h> and the flag word musl 1.2.6 passes for pthread_create
 * (userspace/musl pin, src/thread/pthread_create.c:243-245: VM|FS|FILES|SIGHAND|THREAD|SYSVSEM|SETTLS|PARENT_SETTID|CHILD_CLEARTID|DETACHED).
 * HOST-TOOL values; says nothing about kernel behaviour. Prints AXV-TEST lines; exit 1 on a failure. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <linux/sched.h>
#include <ax/abi_types.h>
static int pass, fail;
static void check(const char *n, int ok) { printf("AXV-TEST %s clone_abi.%s\n", ok ? "PASS" : "FAIL", n); if (ok) pass++; else fail++; }
int main(void)
{
	printf("AXV-TEST BEGIN clone_abi\n");
#define EQ(x) check(#x "_equals_host", (unsigned long)AX_##x == (unsigned long)x)
	EQ(CLONE_VM); EQ(CLONE_FS); EQ(CLONE_FILES); EQ(CLONE_SIGHAND); EQ(CLONE_THREAD); EQ(CLONE_SYSVSEM); EQ(CLONE_SETTLS);
	EQ(CLONE_PARENT_SETTID); EQ(CLONE_CHILD_CLEARTID); EQ(CLONE_DETACHED); EQ(CLONE_CHILD_SETTID);
	check("sysvsem_is_0x40000", AX_CLONE_SYSVSEM == 0x00040000);
	check("detached_is_0x400000", AX_CLONE_DETACHED == 0x00400000);
	const unsigned long musl = AX_CLONE_VM | AX_CLONE_FS | AX_CLONE_FILES | AX_CLONE_SIGHAND | AX_CLONE_THREAD | AX_CLONE_SYSVSEM |
	                           AX_CLONE_SETTLS | AX_CLONE_PARENT_SETTID | AX_CLONE_CHILD_CLEARTID | AX_CLONE_DETACHED;
	check("musl_pthread_create_mask_is_0x7d0f00", musl == 0x7d0f00UL);
	check("clone_parent_not_in_musl_mask", (musl & CLONE_PARENT) == 0);
	printf("AXV-TEST END clone_abi pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}
