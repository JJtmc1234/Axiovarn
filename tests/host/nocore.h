/* SPDX-License-Identifier: MIT */
/* No core dumps from host tests (rule from Archie). Including this header is enough: a static
 * constructor runs before main() and makes the process non-dumpable (prctl PR_SET_DUMPABLE 0) and
 * RLIMIT_CORE 0, then verifies both. If either call fails or the check does not read back 0 it
 * says so on stderr and exits 70, so a test can never silently run dumpable.
 * Why a constructor: a wrapper that sets dumpable and then exec()s does NOT work (execve resets it
 * to 1), and `ulimit -c 0` does not stop systemd-coredump. ax_test_nocore() stays for tests that
 * still call it from main(); it is idempotent. Tests must never raise SEGV/ABRT/BUS/FPE/ILL. */
#ifndef AX_HOST_NOCORE_H
#define AX_HOST_NOCORE_H
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/prctl.h>
static inline void ax_test_nocore(void)
{
	struct rlimit rl = { 0, 0 };
	int e1 = setrlimit(RLIMIT_CORE, &rl);
	int e2 = prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	struct rlimit got = { 1, 1 };
	if (e1 != 0 || e2 != 0 || getrlimit(RLIMIT_CORE, &got) != 0 || got.rlim_cur != 0 ||
	    prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0) {
		static const char m[] = "nocore: could not make the process non-dumpable; refusing to run\n";
		if (write(2, m, sizeof m - 1) < 0) { /* nothing more to do */ }
		_exit(70);
	}
}
__attribute__((constructor(101), unused)) static void ax_test_nocore_ctor(void) { ax_test_nocore(); }
#endif
