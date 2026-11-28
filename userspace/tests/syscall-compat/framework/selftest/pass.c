/* SPDX-License-Identifier: MIT */
/* Framework self-test, must all pass (or skip). Run by selftest.sh. */
#include "axt.h"

AXT_TEST(getpid_positive) { AXT_EXPECT_TRUE(axt_syscall0(AX_SYS_getpid) > 0); }
AXT_TEST(close_badfd) { AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, -1), -AX_EBADF); }
AXT_TEST(unknown_syscall_enosys) { AXT_EXPECT_ERRNO(axt_syscall0(5000), -AX_ENOSYS); }
AXT_TEST(skip_example) { AXT_SKIP("feature not in the subset"); }
AXT_TEST(scratch_create_and_clean) {
    char p[300];
    AXT_ASSERT_EQ(axt_path(p, sizeof p, "f"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)p, AX_O_CREAT | AX_O_WRONLY, 0600);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_write, fd, (long)"hi", 2), 2);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_close, fd), 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)p), 0);
}
AXT_TEST(scratch_dir_is_fresh) {
    char p[300]; AXT_ASSERT_EQ(axt_path(p, sizeof p, "f"), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_access, (long)p, 0), -AX_ENOENT);
}
AXT_TEST(six_args_regs) { /* pread64 consumes r10, mmap consumes r10/r8/r9: lost registers are detected */
    char p[300], buf[4] = {0}; AXT_ASSERT_EQ(axt_path(p, sizeof p, "six"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)p, AX_O_CREAT | AX_O_RDWR, 0600);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pwrite64, fd, (long)"abcdef", 6, 4096), 6);   /* r10 = offset */
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)buf, 2, 4099), 2);        /* r10 */
    AXT_EXPECT_TRUE(buf[0] == 'd' && buf[1] == 'e');
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pwrite64, fd, (long)"", 0, 8191), 0);
    long m = axt_syscall6(AX_SYS_mmap, 0, 4096, AX_PROT_READ, AX_MAP_PRIVATE, fd, 4096); /* r10, r8=fd, r9=offset */
    AXT_ASSERT_GE(m, 0 + 4096);   /* an address, not -errno */
    AXT_EXPECT_EQ(((volatile char *)m)[1], 'b');
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_munmap, m, 4096), 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_close, fd), 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)p), 0);
}
static void *(*volatile vmemmove)(void *, const void *, axt_size_t) = memmove;
static void *(*volatile vmemset)(void *, int, axt_size_t) = memset;
static int (*volatile vmemcmp)(const void *, const void *, axt_size_t) = memcmp;
AXT_TEST(mem_helpers) {
    char a[16]; vmemset(a, 'x', 16); a[0] = 'a'; a[1] = 'b'; a[2] = 'c';
    vmemmove(a + 1, a, 3);                                    /* overlapping, forward */
    AXT_EXPECT_TRUE(a[0] == 'a' && a[1] == 'a' && a[2] == 'b' && a[3] == 'c' && a[4] == 'x');
    vmemmove(a, a + 1, 3);                                    /* overlapping, backward */
    AXT_EXPECT_TRUE(a[0] == 'a' && a[1] == 'b' && a[2] == 'c');
    AXT_EXPECT_TRUE(vmemcmp("abc", "abd", 3) < 0);
    AXT_EXPECT_TRUE(vmemcmp("abd", "abc", 3) > 0);
    AXT_EXPECT_EQ(vmemcmp("abc", "abd", 2), 0);
}
static int child_ok(void) { AXT_EXPECT_EQ(1, 1); return 0; }
AXT_TEST(spawn_child_ok) { long pid = axt_spawn(child_ok); AXT_ASSERT_GE(pid, 1); AXT_EXPECT_CHILD_OK(pid); }
