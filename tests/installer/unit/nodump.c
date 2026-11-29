/* SPDX-License-Identifier: MIT */
/* Link this into any installer test binary. The constructor runs before main(), inside the binary
 * itself, so a fault early in startup (sanitizer init, libc init) cannot leave a core dump.
 * A wrapper that sets PR_SET_DUMPABLE and then exec()s does not work: execve resets the flag,
 * and `ulimit -c 0` alone does not stop the systemd-coredump journal entry or the desktop popup. */
#include <sys/prctl.h>
#include <sys/resource.h>

__attribute__((constructor)) static void axv_nodump(void)
{
	struct rlimit z = {0, 0};
	prctl(PR_SET_DUMPABLE, 0);
	setrlimit(RLIMIT_CORE, &z);
}
