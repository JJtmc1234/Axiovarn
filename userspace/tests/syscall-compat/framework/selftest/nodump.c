/* SPDX-License-Identifier: MIT */
/* Proves the framework makes the process non-dumpable before tests run (host only: needs a kernel
 * with prctl). Reads PR_GET_DUMPABLE only. It never raises a core-dumping signal. */
#include "axt.h"

static int child_dumpable_is_zero(void) { AXT_EXPECT_EQ(axt_get_dumpable(), 0); return 0; }
static int child_rearm(void) {
    AXT_EXPECT_EQ(axt_syscall5(157, 4 /* PR_SET_DUMPABLE */, 1, 0, 0, 0), 0);   /* what execve() does */
    AXT_EXPECT_EQ(axt_get_dumpable(), 1);                                          /* getter reads real state */
    AXT_EXPECT_EQ(axt_make_nondumpable(), 0);
    AXT_EXPECT_EQ(axt_get_dumpable(), 0);
    return 0;
}

AXT_TEST(runner_is_nondumpable) { AXT_EXPECT_EQ(axt_get_dumpable(), 0); }
AXT_TEST(fork_child_inherits_nondumpable) { AXT_EXPECT_CHILD_OK(axt_spawn(child_dumpable_is_zero)); }
AXT_TEST(rearm_after_exec_helper) {
    AXT_EXPECT_CHILD_OK(axt_spawn(child_rearm));
    AXT_EXPECT_EQ(axt_get_dumpable(), 0);   /* the child's change never touched the runner */
}
