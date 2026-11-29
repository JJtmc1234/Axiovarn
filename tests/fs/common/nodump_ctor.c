/* SPDX-License-Identifier: MIT */
/* Linked into every host test binary: the process makes itself non-dumpable before main(), so a crash can never
 * produce a core dump (and no systemd-coredump entry or desktop popup). ulimit -c 0 and a wrapper's prctl do not
 * help: execve resets the dumpable flag, so the test binary itself must do it. fork() keeps the flag. */
#include <sys/prctl.h>

__attribute__((constructor(101))) static void axv_nodump_ctor(void)
{
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
