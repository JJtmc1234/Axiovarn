/* SPDX-License-Identifier: MIT */
/* SAFE negative control (does NOT crash): after the constructor from nocore.h ran, the process must
 * be non-dumpable and RLIMIT_CORE must be 0. */
#include <stdio.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include "../nocore.h"
int main(void)
{
	struct rlimit rl;
	int d = prctl(PR_GET_DUMPABLE, 0, 0, 0, 0);
	int r = getrlimit(RLIMIT_CORE, &rl);
	printf("AXV-TEST BEGIN host_nocore\n");
	printf("AXV-TEST %s host_nocore.dumpable_is_0 (got %d)\n", d == 0 ? "PASS" : "FAIL", d);
	printf("AXV-TEST %s host_nocore.rlimit_core_is_0\n", (r == 0 && rl.rlim_cur == 0) ? "PASS" : "FAIL");
	int bad = (d != 0) + !(r == 0 && rl.rlim_cur == 0);
	printf("AXV-TEST END host_nocore pass=%d fail=%d skip=0\n", 2 - bad, bad);
	return bad ? 1 : 0;
}
