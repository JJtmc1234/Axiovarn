/* SPDX-License-Identifier: MIT */
/* Shared by every xHCI host test, fuzzer and mutant binary. Before main it (1) makes the process non-dumpable and
 * sets RLIMIT_CORE=0, and (2) installs handlers for SEGV/ABRT/BUS/FPE/ILL that print one line and _exit(99), so a
 * crashing test or mutant ends with exit code 99 instead of a core dump (which pops a desktop notification).
 * Include it once in any .c that is linked into the binary (fakexhci.c already does, so every binary has it).
 * Tests must never raise these signals on purpose. Run ASan/UBSan binaries with handle_segv=0:handle_abort=0 etc.
 * (tests/host/xhci/run.sh sets them) so ASan does not replace these handlers. */
#ifndef AX_XHCI_NODUMP_H
#define AX_XHCI_NODUMP_H
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

static void ax_nodump_handler(int sig)
{
	static const char m[] = "MOCK CRASH: fatal signal in test binary, exit 99 (no core dump)\n";
	(void)sig;
	(void)!write(2, m, sizeof(m) - 1);
	_exit(99);
}

__attribute__((constructor(101))) static void ax_nodump_ctor(void)
{
	struct rlimit z = { 0, 0 };
	struct sigaction sa;
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	setrlimit(RLIMIT_CORE, &z);
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = ax_nodump_handler;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGFPE, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);
}
#endif
