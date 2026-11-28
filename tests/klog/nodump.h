/* SPDX-License-Identifier: MIT */
/* Include once per test binary. Marks the process non-dumpable BEFORE main, so a crash or abort
 * in a host test cannot write a core file or reach systemd-coredump (Archie's no-core-dump rule).
 * A constructor is required: a wrapper that sets it and then execs would reset the flag. */
#ifndef KLOG_NODUMP_H
#define KLOG_NODUMP_H
#ifdef __linux__
#include <sys/prctl.h>
__attribute__((constructor(101))) static void klog_test_no_core_dump(void)
{
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
#endif
#endif
