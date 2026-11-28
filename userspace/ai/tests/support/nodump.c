/* SPDX-License-Identifier: MIT */
/* nodump.c: host-test guard (T040). Linked into every host-test binary and into the phase 0
 * axai and aictl builds. Marks the process non-dumpable before main() so that a crash during
 * a host test cannot produce a core dump or a systemd-coredump desktop popup. A wrapper that
 * calls prctl and then execs does NOT work: execve resets dumpable to 1. Only compiled on Linux
 * hosts; elsewhere it is empty. */
#ifdef __linux__
#include <sys/prctl.h>

__attribute__((constructor)) static void ai_nodump(void)
{
	(void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
#endif
