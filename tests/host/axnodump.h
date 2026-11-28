/* SPDX-License-Identifier: MIT */
/* Force-included (-include tests/host/axnodump.h) into every PCI, ECAM, io, RTC and ACPI host test, fuzzer
 * and mutant build. Two layers, so a crash can never raise a desktop "Process crashed" popup:
 *  1. random/nodump.h: constructor, runs before main: prctl(PR_SET_DUMPABLE, 0) and RLIMIT_CORE 0.
 *  2. fatal-signal handler: SEGV, ABRT, BUS, FPE, ILL print one line and _exit(99), so a crashing
 *     mutant exits with a status instead of dying by signal.
 * The runners also set ASAN_OPTIONS/UBSAN_OPTIONS abort_on_error=0, so a sanitizer report exits with a
 * status and does not raise SIGABRT. Nothing in the tests raises these signals on purpose. */
#ifndef AX_HOST_AXNODUMP_H
#define AX_HOST_AXNODUMP_H
#include "random/nodump.h"
#include <signal.h>
#include <string.h>
#include <unistd.h>
static void ax_test_fatal(int sig)
{
	static const char msg[] = "ax-test: fatal signal, exiting 99 (no core dump)\n";
	(void)sig;
	(void)!write(2, msg, sizeof msg - 1);
	_exit(99);
}
__attribute__((constructor)) static void ax_test_fatal_install(void)
{
	struct sigaction sa;
	static const int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL };
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = ax_test_fatal;
	sigemptyset(&sa.sa_mask);
	for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
		(void)sigaction(sigs[i], &sa, NULL);
}
#endif
