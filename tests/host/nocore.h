/* SPDX-License-Identifier: MIT */
/* Call first thing in main(): no core dump, not dumpable, so a crash can never raise a
 * desktop "Process crashed" popup (rule from Archie). */
#ifndef AX_HOST_NOCORE_H
#define AX_HOST_NOCORE_H
#include <sys/resource.h>
#include <sys/prctl.h>
static inline void ax_test_nocore(void)
{
	struct rlimit rl = { 0, 0 };
	(void)setrlimit(RLIMIT_CORE, &rl);
	(void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
#endif
