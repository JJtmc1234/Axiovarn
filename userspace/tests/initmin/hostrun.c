/* SPDX-License-Identifier: MIT */
/* Host-only crash-safe runner for the initmin variants.
 * PR_SET_DUMPABLE is reset by execve, and the variants cannot call prctl themselves (they issue only
 * write and exit_group), so a faulting binary is NEVER left to take SIGSEGV: the tracee is ptrace-stopped
 * at signal delivery and killed with SIGKILL first, so no core dump can be produced.
 * Also sets RLIMIT_CORE 0. Usage: hostrun exit0|exit7|fault FILE
 * Prints AXV-TEST markers; exit 0 only if the observed behaviour equals the expectation. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc != 3) { fprintf(stderr, "usage: hostrun exit0|exit7|fault FILE\n"); return 2; }
	const char *mode = argv[1];
	/* Own dumpable off and VERIFIED, before anything else (the tracee gets it reset by exec; see header). */
	if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0 || prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0) {
		fprintf(stderr, "hostrun: cannot make this process non-dumpable, refusing to run\n"); return 2;
	}
	struct rlimit z = {0, 0};
	if (setrlimit(RLIMIT_CORE, &z)) { perror("setrlimit"); return 2; }
	pid_t p = fork();
	if (p < 0) { perror("fork"); return 2; }
	if (p == 0) {
		prctl(PR_SET_DUMPABLE, 0);            /* reset by exec anyway; the tracer is the real guard */
		ptrace(PTRACE_TRACEME, 0, 0, 0);
		execl(argv[2], argv[2], (char *)0);
		_exit(127);
	}
	int st, opt = 0, pass = 0, fail = 0, saw_segv = 0; long addr = -1;
	printf("AXV-TEST BEGIN initmin_host\n"); fflush(stdout);
	for (;;) {
		if (waitpid(p, &st, 0) < 0) { perror("waitpid"); return 2; }
		if (WIFSTOPPED(st)) {
			int sig = WSTOPSIG(st);
			if (!opt) { ptrace(PTRACE_SETOPTIONS, p, 0, (void *)PTRACE_O_EXITKILL); opt = 1; }  /* tracee dies if we do */
			if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGABRT) {
				siginfo_t si; memset(&si, 0, sizeof si);
				ptrace(PTRACE_GETSIGINFO, p, 0, &si);
				saw_segv = sig == SIGSEGV; addr = (long)si.si_addr;
				kill(p, SIGKILL);               /* before delivery: no core dump possible */
				ptrace(PTRACE_CONT, p, 0, (void *)SIGKILL);
				continue;
			}
			ptrace(PTRACE_CONT, p, 0, (sig == SIGTRAP) ? 0 : (void *)(long)sig);
			continue;
		}
		break;
	}
	int ok;
	if (!strcmp(mode, "exit0")) ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && !saw_segv;
	else if (!strcmp(mode, "exit7")) ok = WIFEXITED(st) && WEXITSTATUS(st) == 7;
	else if (!strcmp(mode, "fault")) ok = saw_segv && addr == 0 && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL && !WCOREDUMP(st);
	else { fprintf(stderr, "bad mode\n"); return 2; }
	printf("hostrun: status=0x%04x saw_segv=%d fault_addr=0x%lx\n", st, saw_segv, addr < 0 ? 0 : (unsigned long)addr);
	if (ok) { pass++; printf("AXV-TEST PASS initmin_host.%s\n", mode); }
	else { fail++; printf("AXV-TEST FAIL initmin_host.%s\n", mode); }
	printf("AXV-TEST END initmin_host pass=%d fail=%d skip=0\n", pass, fail);
	return fail != 0;
}
