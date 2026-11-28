/* SPDX-License-Identifier: MIT */
/* sigstatus: wait-status oracle for deliberately crashing children.
 * Each child calls prctl(PR_SET_DUMPABLE, 0) BEFORE crashing, so no core dump
 * / systemd-coredump entry is created (ulimit -c 0 is not enough on Mother).
 * The parent prints the raw wait(2) status of each. A signal death with no
 * core is status == signo (SIGABRT 0x0006, SIGSEGV 0x000b, SIGQUIT 0x0003);
 * 0x80 would mean a core was dumped. Output uses plain lines, not AXV-TEST. */
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/wait.h>

enum { C_ABORT, C_RAISE_ABRT, C_SEGV, C_RAISE_QUIT, C_N };
static const char *nm[C_N] = { "abort()", "raise(SIGABRT)", "null write (SIGSEGV)", "raise(SIGQUIT)" };
static const int want[C_N] = { 0x0006, 0x0006, 0x000b, 0x0003 };

static void child(int k)
{
	if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0) _exit(99);   /* never crash if it did not take */
	if (prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0) _exit(98);
	switch (k) {
	case C_ABORT: abort(); break;
	case C_RAISE_ABRT: raise(SIGABRT); break;
	case C_SEGV: *(volatile int *)0 = 1; break;
	case C_RAISE_QUIT: raise(SIGQUIT); break;
	}
	_exit(97);
}

int main(void)
{
	int bad = 0;
	for (int k = 0; k < C_N; k++) {
		fflush(stdout);
		pid_t p = fork();
		if (p < 0) return 2;
		if (p == 0) child(k);
		int st = 0;
		if (waitpid(p, &st, 0) != p) return 2;
		int ok = st == want[k];
		printf("%-22s status=0x%04x expect=0x%04x %s\n", nm[k], st, want[k], ok ? "OK" : "MISMATCH");
		if (!ok) bad = 1;
	}
	return bad;
}
