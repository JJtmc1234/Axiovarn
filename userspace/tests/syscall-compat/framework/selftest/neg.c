/* SPDX-License-Identifier: MIT */
/* Negative framework self-test: every test here MUST be reported "not ok" (selftest.sh
 * checks exactly fail=8 pass=2 skip=1 and exit status 1). Order matters: tests after the
 * stray-child test never run (the runner exits 1), so it is last. */
#include "axt.h"

AXT_TEST(expect_eq_fails) { AXT_EXPECT_EQ(1, 2); }
AXT_TEST(expect_errno_fails) { AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, -1), -AX_ENOENT); }
AXT_TEST(assert_returns_early) { AXT_ASSERT_TRUE(0); AXT_FAIL("not reached"); }
AXT_TEST(multiple_failures) { AXT_EXPECT_EQ(1, 2); AXT_EXPECT_EQ(3, 4); }
AXT_TEST(leaves_file_in_scratch) {
    char p[300]; AXT_ASSERT_EQ(axt_path(p, sizeof p, "leak"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)p, AX_O_CREAT | AX_O_WRONLY, 0600);
    AXT_ASSERT_GE(fd, 0); axt_syscall1(AX_SYS_close, fd);  /* never unlinked */
}
AXT_TEST(empty_test_no_assertions) { }
static int child_fails(void) { AXT_EXPECT_EQ(1, 2); return 0; }
AXT_TEST(spawn_child_failure_detected) { long pid = axt_spawn(child_fails); AXT_ASSERT_GE(pid, 1); AXT_EXPECT_CHILD_OK(pid); }
static int child_quick(void) { return 0; }
AXT_TEST(leaked_zombie_child) { long pid = axt_spawn(child_quick); AXT_ASSERT_GE(pid, 1); /* never waited */
    struct ax_timespec ts = { 0, 50000000 }; axt_syscall2(AX_SYS_nanosleep, (long)&ts, 0); AXT_EXPECT_TRUE(1); }
AXT_TEST(control_passes) { AXT_EXPECT_EQ(2, 2); }
AXT_TEST(control_skips) { AXT_SKIP("control"); }
AXT_TEST(stray_child_returns_into_runner) {   /* LAST: the runner must kill the child and exit 1 */
    long pid = axt_syscall0(AX_SYS_fork);
    if (pid == 0) { AXT_EXPECT_EQ(0, 0); return; }          /* wrong: child returns into the runner */
    int st; axt_wait(pid, &st);
    AXT_EXPECT_EQ(st, 256);                                 /* child must have exited with code 1 */
}
