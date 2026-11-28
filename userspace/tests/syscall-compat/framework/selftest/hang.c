/* SPDX-License-Identifier: MIT */
/* Negative self-test for run-host.sh: hangs (and leaves a hanging child) past any short AXT_TIMEOUT.
 * run-host.sh must print "TIMEOUT", exit non-zero and leave no process behind. */
#include "axt.h"
static void sleep_long(void) {
    struct ax_timespec ts = { 60, 0 };
    for (;;) axt_syscall2(AX_SYS_nanosleep, (long)&ts, 0);
}
static int hang_child(void) { sleep_long(); return 0; }
AXT_TEST(hangs_with_child) {
    long pid = axt_spawn(hang_child);
    AXT_ASSERT_GE(pid, 1);
    sleep_long();
}
