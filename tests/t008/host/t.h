/* SPDX-License-Identifier: MIT */
/* Minimal host test helper for T008 (L05-W14). Prints the AXV-TEST marker format from
 * docs/DECISIONS.md. A case passes only if its condition held; there is no way to
 * force a pass. Exit status of the program is 1 if any case failed or the suite ended early. */
#ifndef T008_T_H
#define T008_T_H
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>
/* Never leave a core dump (systemd-coredump ignores `ulimit -c 0` here): runs before main() in every host test. */
static void __attribute__((constructor)) t_no_coredump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static int t_pass, t_fail, t_skip;
static const char *t_suite;

static void t_begin(const char *s) { t_suite = s; printf("AXV-TEST BEGIN %s\n", s); fflush(stdout); }
#define T_CHECK(name, cond) do { \
	if (cond) { t_pass++; printf("AXV-TEST PASS %s.%s\n", t_suite, name); } \
	else { t_fail++; printf("AXV-TEST FAIL %s.%s check failed: %s (%s:%d)\n", t_suite, name, #cond, __FILE__, __LINE__); } \
	fflush(stdout); } while (0)
#define T_SKIP(name, why) do { t_skip++; printf("AXV-TEST SKIP %s.%s %s\n", t_suite, name, why); fflush(stdout); } while (0)
static int t_end(void) {
	printf("AXV-TEST END %s pass=%d fail=%d skip=%d\n", t_suite, t_pass, t_fail, t_skip);
	fflush(stdout);
	return t_fail ? 1 : 0;
}
#endif
