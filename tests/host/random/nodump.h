/* SPDX-License-Identifier: MIT */
/* Included by every test in this directory: no core dump or crash popup can come from a test
 * or mutation binary, even if the code under test (or a mutant of it) crashes. */
#ifndef AX_TEST_NODUMP_H
#define AX_TEST_NODUMP_H
#include <sys/prctl.h>
#include <sys/resource.h>
__attribute__((constructor)) static void ax_test_nodump(void)
{
	struct rlimit z = {0, 0};
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	setrlimit(RLIMIT_CORE, &z);
}
#endif
