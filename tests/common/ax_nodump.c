/* SPDX-License-Identifier: MIT */
/*
 * ax_nodump.c - make a host test binary non-dumpable before main().
 *
 * Link this object into EVERY host test (see tests/common/README.md). A constructor in the
 * test binary itself is the only thing that works: `ulimit -c 0` still lets systemd-coredump
 * log the crash, and a wrapper that sets PR_SET_DUMPABLE then execs loses it (execve resets
 * the dumpable flag). Priority 101 is the earliest slot available to user code.
 *
 * No output, no libc beyond prctl() and setrlimit(). Errors are ignored on purpose: this runs
 * before main() and must never itself fail a test.
 */
#include <sys/prctl.h>
#include <sys/resource.h>

/* Named by AX_NODUMP_LDFLAGS (-Wl,-u,ax_nodump_linked): forces the linker to pull this object out of
 * a static archive, where nothing else references it. A plain .o on the link line needs no flag. */
const int ax_nodump_linked = 1;

__attribute__((constructor(101), used))
static void ax_nodump_init(void)
{
	struct rlimit rl = { 0, 0 };

	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	setrlimit(RLIMIT_CORE, &rl);
}
