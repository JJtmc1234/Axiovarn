// SPDX-License-Identifier: MIT
/* Force-included into every host test built by run.sh (-include). A crashing test must never leave a core
 * dump: ulimit -c 0 is not enough (execve resets the dumpable flag), so the binary clears it itself before main. */
#ifndef APM_NODUMP_H
#define APM_NODUMP_H
#ifdef __linux__
#include <sys/prctl.h>
static void __attribute__((constructor, unused)) apm_nodump(void)
{
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
#endif
#endif
