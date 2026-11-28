/* SPDX-License-Identifier: MIT */
/* T014 syscall-compat group "time": clocks, sleeping, poll/select on pipes, sched_yield,
 * getrusage, getrandom. Subset entries only (kernel/include/ax/syscall.h). Calls outside the
 * subset are AXT_SKIPped with a reason (see README.md in this directory).
 *
 * Wall-clock time (RTC) is T024: nothing here asserts the wall clock is correct, only its
 * layout and ranges. Entropy quality is T020: only length/flag/pointer behaviour is checked.
 * Timing bounds are deliberately generous (upper bounds >= 1 s) so host runs are not flaky;
 * lower bounds ("sleeps at least N") are exact because Linux and Axiovarn both guarantee them. */
#include "axt.h"

/* ax_pollfd, AX_POLL*, ax_fd_set/fds_bits, ax_rusage, AX_RUSAGE_*, AX_CLOCK_*, AX_GRND_* come from
 * <ax/abi_types.h>; AX_TIMER_ABSTIME (still missing there) comes from the stopgap axt_linux.h. */
#include "axt_linux.h"

#define NS_PER_S 1000000000L
#define BAD_PTR ((long)1)
#define KERNEL_PTR ((long)0xffff800000000000UL)

_Static_assert(sizeof(struct ax_timespec) == 16, "ax_timespec size");
_Static_assert(__builtin_offsetof(struct ax_timespec, tv_nsec) == 8, "ax_timespec layout");
_Static_assert(sizeof(struct ax_timeval) == 16, "ax_timeval size");
_Static_assert(sizeof(struct ax_pollfd) == 8, "ax_pollfd size");
_Static_assert(sizeof(struct ax_rusage) == 144, "ax_rusage size");

static long clk(long id, struct ax_timespec *ts) { return axt_syscall2(AX_SYS_clock_gettime, id, (long)ts); }
static long mono_ns(void) {
    struct ax_timespec ts;
    if (clk(AX_CLOCK_MONOTONIC, &ts) != 0) return -1;
    return ts.tv_sec * NS_PER_S + ts.tv_nsec;
}
static long nsleep(long sec, long nsec) {
    struct ax_timespec r = { sec, nsec };
    return axt_syscall2(AX_SYS_nanosleep, (long)&r, 0);
}
static void fd_set_bit(ax_fd_set *s, int fd) { s->fds_bits[fd / 64] |= 1UL << (fd % 64); }
static int fd_isset(const ax_fd_set *s, int fd) { return (int)((s->fds_bits[fd / 64] >> (fd % 64)) & 1); }
static void fd_zero(ax_fd_set *s) { for (int i = 0; i < AX_FD_SETSIZE / 64; i++) s->fds_bits[i] = 0; }

/* ---------------- clock_gettime ---------------- */
// AXT-TEST: clock_gettime_monotonic_never_backwards
// AXT-COVERS: clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_gettime_monotonic_never_backwards) {
    struct ax_timespec ts;
    AXT_ASSERT_EQ(clk(AX_CLOCK_MONOTONIC, &ts), 0);
    long prev = ts.tv_sec * NS_PER_S + ts.tv_nsec;
    for (int i = 0; i < 2000; i++) {
        AXT_ASSERT_EQ(clk(AX_CLOCK_MONOTONIC, &ts), 0);
        AXT_EXPECT_TRUE(ts.tv_nsec >= 0 && ts.tv_nsec < NS_PER_S);
        long now = ts.tv_sec * NS_PER_S + ts.tv_nsec;
        if (now < prev) { AXT_FAIL("monotonic clock went backwards"); return; }
        prev = now;
    }
}
// AXT-TEST: clock_gettime_all_basic_clocks_layout
// AXT-COVERS: clock_gettime
// AXT-ERRNO: clock_gettime=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_gettime_all_basic_clocks_layout) {
    static const long ids[] = { AX_CLOCK_REALTIME, AX_CLOCK_MONOTONIC, AX_CLOCK_MONOTONIC_RAW,
                                AX_CLOCK_BOOTTIME, AX_CLOCK_PROCESS_CPUTIME_ID };
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        struct ax_timespec ts; memset(&ts, 0xAA, sizeof ts);
        long r = clk(ids[i], &ts);
        if (r == -AX_EINVAL) continue;   /* a clock may be absent; EINVAL is the only legal refusal */
        AXT_EXPECT_EQ(r, 0);
        AXT_EXPECT_TRUE(ts.tv_nsec >= 0 && ts.tv_nsec < NS_PER_S);
        AXT_EXPECT_TRUE(ts.tv_sec >= 0);   /* wall-clock value itself is not checked (T024) */
    }
}
// AXT-TEST: clock_gettime_both_fields_written
// AXT-COVERS: clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_gettime_both_fields_written) {
    struct ax_timespec ts; memset(&ts, 0x7f, sizeof ts);   /* huge nsec: invalid unless overwritten */
    AXT_ASSERT_EQ(clk(AX_CLOCK_MONOTONIC, &ts), 0);
    AXT_EXPECT_TRUE(ts.tv_nsec >= 0 && ts.tv_nsec < NS_PER_S);
    AXT_EXPECT_TRUE(ts.tv_sec != 0x7f7f7f7f7f7f7f7fL);
}
// AXT-TEST: clock_gettime_invalid_clock_einval
// AXT-COVERS: clock_gettime
// AXT-ERRNO: clock_gettime=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_gettime_invalid_clock_einval) {
    struct ax_timespec ts;
    AXT_EXPECT_ERRNO(clk(9999, &ts), -AX_EINVAL);
    AXT_EXPECT_ERRNO(clk(12345, &ts), -AX_EINVAL);
}
// AXT-TEST: clock_gettime_bad_pointer_efault
// AXT-COVERS: clock_gettime
// AXT-ERRNO: clock_gettime=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_gettime_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(clk(AX_CLOCK_MONOTONIC, (struct ax_timespec *)BAD_PTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(clk(AX_CLOCK_MONOTONIC, (struct ax_timespec *)0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(clk(AX_CLOCK_MONOTONIC, (struct ax_timespec *)KERNEL_PTR), -AX_EFAULT);
}

/* ---------------- clock_getres ---------------- */
// AXT-TEST: clock_getres_monotonic_sane
// AXT-COVERS: clock_getres
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_getres_monotonic_sane) {
    struct ax_timespec r; memset(&r, 0xAA, sizeof r);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_clock_getres, AX_CLOCK_MONOTONIC, (long)&r), 0);
    AXT_EXPECT_EQ(r.tv_sec, 0);                       /* resolution is below one second */
    AXT_EXPECT_TRUE(r.tv_nsec >= 1 && r.tv_nsec < NS_PER_S);
}
// AXT-TEST: clock_getres_null_res_ok
// AXT-COVERS: clock_getres
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_getres_null_res_ok) {
    /* Linux: res may be NULL, the call then only validates the clock id. */
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_clock_getres, AX_CLOCK_MONOTONIC, 0), 0);
}
// AXT-TEST: clock_getres_invalid_clock_einval
// AXT-COVERS: clock_getres
// AXT-ERRNO: clock_getres=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_getres_invalid_clock_einval) {
    struct ax_timespec r;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_clock_getres, 9999, (long)&r), -AX_EINVAL);
}
// AXT-TEST: clock_getres_bad_pointer_efault
// AXT-COVERS: clock_getres
// AXT-ERRNO: clock_getres=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_getres_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_clock_getres, AX_CLOCK_MONOTONIC, BAD_PTR), -AX_EFAULT);
}

/* ---------------- gettimeofday ---------------- */
// AXT-TEST: gettimeofday_layout_and_range
// AXT-COVERS: gettimeofday
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(gettimeofday_layout_and_range) {
    struct ax_timeval tv; memset(&tv, 0xAA, sizeof tv);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_gettimeofday, (long)&tv, 0), 0);
    AXT_EXPECT_TRUE(tv.tv_usec >= 0 && tv.tv_usec < 1000000);
    AXT_EXPECT_TRUE(tv.tv_sec >= 0);                  /* wall value not checked (T024) */
}
// AXT-TEST: gettimeofday_null_tv_and_tz_ok
// AXT-COVERS: gettimeofday
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(gettimeofday_null_tv_and_tz_ok) {
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_gettimeofday, 0, 0), 0);
}
// AXT-TEST: gettimeofday_bad_pointer_efault
// AXT-COVERS: gettimeofday
// AXT-ERRNO: gettimeofday=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(gettimeofday_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_gettimeofday, BAD_PTR, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_gettimeofday, KERNEL_PTR, 0), -AX_EFAULT);
}

/* ---------------- nanosleep / clock_nanosleep ---------------- */
// AXT-TEST: nanosleep_sleeps_at_least_requested
// AXT-COVERS: nanosleep,clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(nanosleep_sleeps_at_least_requested) {
    long t0 = mono_ns();
    AXT_ASSERT_TRUE(t0 >= 0);
    AXT_ASSERT_EQ(nsleep(0, 30 * 1000000L), 0);
    long dt = mono_ns() - t0;
    AXT_EXPECT_TRUE(dt >= 30 * 1000000L);
    AXT_EXPECT_TRUE(dt < 3 * NS_PER_S);               /* generous upper bound for loaded hosts/QEMU */
}
// AXT-TEST: nanosleep_zero_returns_promptly
// AXT-COVERS: nanosleep,clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(nanosleep_zero_returns_promptly) {
    long t0 = mono_ns();
    AXT_EXPECT_EQ(nsleep(0, 0), 0);
    AXT_EXPECT_TRUE(mono_ns() - t0 < 2 * NS_PER_S);
}
// AXT-TEST: nanosleep_invalid_nsec_einval
// AXT-COVERS: nanosleep,clock_gettime
// AXT-ERRNO: nanosleep=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(nanosleep_invalid_nsec_einval) {
    AXT_EXPECT_ERRNO(nsleep(0, NS_PER_S), -AX_EINVAL);
    AXT_EXPECT_ERRNO(nsleep(0, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(nsleep(-1, 0), -AX_EINVAL);
}
// AXT-TEST: nanosleep_bad_pointer_efault
// AXT-COVERS: nanosleep,clock_gettime
// AXT-ERRNO: nanosleep=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(nanosleep_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_nanosleep, BAD_PTR, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_nanosleep, 0, 0), -AX_EFAULT);
}
// AXT-TEST: clock_nanosleep_relative_monotonic
// AXT-COVERS: clock_nanosleep,clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_nanosleep_relative_monotonic) {
    struct ax_timespec r = { 0, 30 * 1000000L };
    long t0 = mono_ns();
    AXT_ASSERT_EQ(axt_syscall4(AX_SYS_clock_nanosleep, AX_CLOCK_MONOTONIC, 0, (long)&r, 0), 0);
    long dt = mono_ns() - t0;
    AXT_EXPECT_TRUE(dt >= 30 * 1000000L);
    AXT_EXPECT_TRUE(dt < 3 * NS_PER_S);
}
// AXT-TEST: clock_nanosleep_absolute_monotonic
// AXT-COVERS: clock_nanosleep,clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_nanosleep_absolute_monotonic) {
    long t0 = mono_ns();
    long target = t0 + 30 * 1000000L;
    struct ax_timespec a = { target / NS_PER_S, target % NS_PER_S };
    AXT_ASSERT_EQ(axt_syscall4(AX_SYS_clock_nanosleep, AX_CLOCK_MONOTONIC, AX_TIMER_ABSTIME, (long)&a, 0), 0);
    long now = mono_ns();
    AXT_EXPECT_TRUE(now >= target);
    AXT_EXPECT_TRUE(now - t0 < 3 * NS_PER_S);
}
// AXT-TEST: clock_nanosleep_absolute_in_past_returns_at_once
// AXT-COVERS: clock_nanosleep,clock_gettime
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_nanosleep_absolute_in_past_returns_at_once) {
    struct ax_timespec a = { 0, 1 };                  /* long ago */
    long t0 = mono_ns();
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_clock_nanosleep, AX_CLOCK_MONOTONIC, AX_TIMER_ABSTIME, (long)&a, 0), 0);
    AXT_EXPECT_TRUE(mono_ns() - t0 < 2 * NS_PER_S);
}
// AXT-TEST: clock_nanosleep_invalid_args
// AXT-COVERS: clock_nanosleep,clock_gettime
// AXT-ERRNO: clock_nanosleep=EFAULT,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clock_nanosleep_invalid_args) {
    struct ax_timespec bad = { 0, NS_PER_S }, ok = { 0, 1000 };
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_clock_nanosleep, AX_CLOCK_MONOTONIC, 0, (long)&bad, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_clock_nanosleep, 9999, 0, (long)&ok, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_clock_nanosleep, AX_CLOCK_MONOTONIC, 0, BAD_PTR, 0), -AX_EFAULT);
}

/* ---------------- poll on pipes ---------------- */
static int mkpipe(int fds[2]) { return (int)axt_syscall2(AX_SYS_pipe2, (long)fds, 0); }
static long do_poll(struct ax_pollfd *p, long n, long ms) { return axt_syscall3(AX_SYS_poll, (long)p, n, ms); }

// AXT-TEST: poll_pipe_not_readable_when_empty_timeout0
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_pipe_not_readable_when_empty_timeout0) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    struct ax_pollfd p = { fd[0], AX_POLLIN, 0x55 };
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 0);
    AXT_EXPECT_EQ(p.revents, 0);                      /* revents is always rewritten */
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: poll_pipe_readable_after_write
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_pipe_readable_after_write) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    AXT_ASSERT_EQ(axt_syscall3(AX_SYS_write, fd[1], (long)"x", 1), 1);
    struct ax_pollfd p = { fd[0], AX_POLLIN, 0 };
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 1);
    AXT_EXPECT_TRUE(p.revents & AX_POLLIN);
    char c; AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd[0], (long)&c, 1), 1);
    AXT_EXPECT_EQ(c, 'x');
    p.revents = 0;
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 0);              /* drained again */
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: poll_pipe_write_end_writable
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_pipe_write_end_writable) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    struct ax_pollfd p = { fd[1], AX_POLLOUT, 0 };
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 1);
    AXT_EXPECT_TRUE(p.revents & AX_POLLOUT);
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: poll_timeout_expires
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_timeout_expires) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    struct ax_pollfd p = { fd[0], AX_POLLIN, 0 };
    long t0 = mono_ns();
    AXT_EXPECT_EQ(do_poll(&p, 1, 50), 0);
    long dt = mono_ns() - t0;
    AXT_EXPECT_TRUE(dt >= 50 * 1000000L);
    AXT_EXPECT_TRUE(dt < 3 * NS_PER_S);
    AXT_EXPECT_EQ(p.revents, 0);
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: poll_hup_when_writer_closed
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_hup_when_writer_closed) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    axt_syscall1(AX_SYS_close, fd[1]);
    struct ax_pollfd p = { fd[0], AX_POLLIN, 0 };
    AXT_EXPECT_EQ(do_poll(&p, 1, 1000), 1);
    AXT_EXPECT_TRUE(p.revents & AX_POLLHUP);          /* POLLIN may or may not accompany it */
    axt_syscall1(AX_SYS_close, fd[0]);
}
// AXT-TEST: poll_invalid_fd_pollnval
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_invalid_fd_pollnval) {
    struct ax_pollfd p = { 1000, AX_POLLIN, 0 };      /* not open in this fresh process */
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 1);
    AXT_EXPECT_EQ(p.revents, AX_POLLNVAL);
}
// AXT-TEST: poll_negative_fd_ignored
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_negative_fd_ignored) {
    struct ax_pollfd p = { -1, AX_POLLIN, 0x55 };
    AXT_EXPECT_EQ(do_poll(&p, 1, 0), 0);
    AXT_EXPECT_EQ(p.revents, 0);
}
// AXT-TEST: poll_nfds_zero_is_pure_timeout
// AXT-COVERS: poll,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_nfds_zero_is_pure_timeout) {
    long t0 = mono_ns();
    AXT_EXPECT_EQ(do_poll(0, 0, 30), 0);
    AXT_EXPECT_TRUE(mono_ns() - t0 >= 30 * 1000000L);
}
// AXT-TEST: poll_bad_pointer_efault
// AXT-COVERS: poll,pipe2
// AXT-ERRNO: poll=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(do_poll((struct ax_pollfd *)BAD_PTR, 1, 0), -AX_EFAULT);
}
static int wake_fds[2];
static int wake_child(void) {                          /* runs in the forked child */
    nsleep(0, 40 * 1000000L);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_write, wake_fds[1], (long)"y", 1), 1);
    return 0;
}
// AXT-TEST: poll_wakes_when_child_writes
// AXT-COVERS: poll,pipe2,fork,wait4,nanosleep
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_wakes_when_child_writes) {
    AXT_ASSERT_EQ(mkpipe(wake_fds), 0);
    long pid = axt_spawn(wake_child);
    /* HOST-ORACLE on Linux, where fork works. On Axiovarn a kernel without fork returns -ENOSYS and this
     * turns the test into a skip, not a pass: it only counts once fork is implemented. */
    if (pid == -AX_ENOSYS) { AXT_SKIP("fork not implemented yet"); }
    AXT_ASSERT_TRUE(pid > 0);
    struct ax_pollfd p = { wake_fds[0], AX_POLLIN, 0 };
    long t0 = mono_ns();
    AXT_EXPECT_EQ(do_poll(&p, 1, 5000), 1);
    AXT_EXPECT_TRUE(p.revents & AX_POLLIN);
    AXT_EXPECT_TRUE(mono_ns() - t0 < 5 * NS_PER_S);
    AXT_EXPECT_CHILD_OK(pid);
    axt_syscall1(AX_SYS_close, wake_fds[0]); axt_syscall1(AX_SYS_close, wake_fds[1]);
}

/* ---------------- select on pipes ---------------- */
static long do_select(long n, ax_fd_set *r, ax_fd_set *w, ax_fd_set *e, struct ax_timeval *tv) {
    return axt_syscall5(AX_SYS_select, n, (long)r, (long)w, (long)e, (long)tv);
}
// AXT-TEST: select_pipe_empty_timeout0
// AXT-COVERS: select,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_pipe_empty_timeout0) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    ax_fd_set r; fd_zero(&r); fd_set_bit(&r, fd[0]);
    struct ax_timeval tv = { 0, 0 };
    AXT_EXPECT_EQ(do_select(fd[0] + 1, &r, 0, 0, &tv), 0);
    AXT_EXPECT_TRUE(!fd_isset(&r, fd[0]));              /* set is rewritten on return */
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: select_pipe_readable_after_write
// AXT-COVERS: select,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_pipe_readable_after_write) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    AXT_ASSERT_EQ(axt_syscall3(AX_SYS_write, fd[1], (long)"x", 1), 1);
    ax_fd_set r; fd_zero(&r); fd_set_bit(&r, fd[0]);
    struct ax_timeval tv = { 0, 0 };
    AXT_EXPECT_EQ(do_select(fd[0] + 1, &r, 0, 0, &tv), 1);
    AXT_EXPECT_TRUE(fd_isset(&r, fd[0]));
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: select_write_end_writable
// AXT-COVERS: select,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_write_end_writable) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    ax_fd_set w; fd_zero(&w); fd_set_bit(&w, fd[1]);
    struct ax_timeval tv = { 0, 0 };
    AXT_EXPECT_EQ(do_select(fd[1] + 1, 0, &w, 0, &tv), 1);
    AXT_EXPECT_TRUE(fd_isset(&w, fd[1]));
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: select_timeout_expires
// AXT-COVERS: select,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_timeout_expires) {
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    ax_fd_set r; fd_zero(&r); fd_set_bit(&r, fd[0]);
    struct ax_timeval tv = { 0, 50000 };
    long t0 = mono_ns();
    AXT_EXPECT_EQ(do_select(fd[0] + 1, &r, 0, 0, &tv), 0);
    long dt = mono_ns() - t0;
    AXT_EXPECT_TRUE(dt >= 50 * 1000000L);
    AXT_EXPECT_TRUE(dt < 3 * NS_PER_S);
    axt_syscall1(AX_SYS_close, fd[0]); axt_syscall1(AX_SYS_close, fd[1]);
}
// AXT-TEST: select_no_sets_is_pure_timeout
// AXT-COVERS: select,pipe2
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_no_sets_is_pure_timeout) {
    struct ax_timeval tv = { 0, 30000 };
    long t0 = mono_ns();
    AXT_EXPECT_EQ(do_select(0, 0, 0, 0, &tv), 0);
    AXT_EXPECT_TRUE(mono_ns() - t0 >= 30 * 1000000L);
}
// AXT-TEST: select_invalid_args
// AXT-COVERS: select,pipe2,close
// AXT-ERRNO: select=EBADF,EFAULT,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(select_invalid_args) {
    /* A just-closed fd below the fd table size: Linux returns EBADF. (An fd beyond the table is
     * silently clamped away by Linux, so a made-up large fd is not a valid probe.) */
    int fd[2]; AXT_ASSERT_EQ(mkpipe(fd), 0);
    axt_syscall1(AX_SYS_close, fd[0]);
    ax_fd_set r; fd_zero(&r); fd_set_bit(&r, fd[0]);
    struct ax_timeval tv = { 0, 0 };
    AXT_EXPECT_ERRNO(do_select(fd[0] + 1, &r, 0, 0, &tv), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd[1]);
    AXT_EXPECT_ERRNO(do_select(-1, 0, 0, 0, &tv), -AX_EINVAL);
    AXT_EXPECT_ERRNO(do_select(1, (ax_fd_set *)BAD_PTR, 0, 0, &tv), -AX_EFAULT);
}

/* ---------------- sched_yield ---------------- */
// AXT-TEST: sched_yield_returns_zero
// AXT-COVERS: sched_yield
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sched_yield_returns_zero) {
    for (int i = 0; i < 100; i++) AXT_ASSERT_EQ(axt_syscall0(AX_SYS_sched_yield), 0);
}

/* ---------------- getrusage ---------------- */
static long cpu_us(const struct ax_rusage *u) {
    return (u->ru_utime.tv_sec + u->ru_stime.tv_sec) * 1000000L + u->ru_utime.tv_usec + u->ru_stime.tv_usec;
}
// AXT-TEST: getrusage_self_layout_and_monotonic
// AXT-COVERS: getrusage
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrusage_self_layout_and_monotonic) {
    struct ax_rusage a, b; memset(&a, 0xAA, sizeof a);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_getrusage, AX_RUSAGE_SELF, (long)&a), 0);
    AXT_EXPECT_TRUE(a.ru_utime.tv_usec >= 0 && a.ru_utime.tv_usec < 1000000);
    AXT_EXPECT_TRUE(a.ru_stime.tv_usec >= 0 && a.ru_stime.tv_usec < 1000000);
    AXT_EXPECT_TRUE(a.ru_utime.tv_sec >= 0 && a.ru_stime.tv_sec >= 0);
    volatile unsigned long x = 0;
    for (long i = 0; i < 20000000L; i++) x = x + (unsigned long)i;   /* burn a little CPU */
    (void)x;
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_getrusage, AX_RUSAGE_SELF, (long)&b), 0);
    AXT_EXPECT_TRUE(cpu_us(&b) >= cpu_us(&a));         /* never decreases; no minimum (tick granularity) */
}
// AXT-TEST: getrusage_children_ok
// AXT-COVERS: getrusage
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrusage_children_ok) {
    struct ax_rusage a; memset(&a, 0xAA, sizeof a);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_getrusage, AX_RUSAGE_CHILDREN, (long)&a), 0);
    AXT_EXPECT_TRUE(a.ru_utime.tv_usec >= 0 && a.ru_utime.tv_usec < 1000000);
}
// AXT-TEST: getrusage_invalid_who_einval
// AXT-COVERS: getrusage
// AXT-ERRNO: getrusage=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrusage_invalid_who_einval) {
    struct ax_rusage a;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getrusage, 99, (long)&a), -AX_EINVAL);
}
// AXT-TEST: getrusage_bad_pointer_efault
// AXT-COVERS: getrusage
// AXT-ERRNO: getrusage=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrusage_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getrusage, AX_RUSAGE_SELF, BAD_PTR), -AX_EFAULT);
}

/* ---------------- getrandom (entropy quality is T020) ---------------- */
// AXT-TEST: getrandom_returns_requested_length
// AXT-COVERS: getrandom
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_returns_requested_length) {
    unsigned char b[64];
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_getrandom, (long)b, 16, 0), 16);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_getrandom, (long)b, 64, 0), 64);
}
// AXT-TEST: getrandom_zero_length
// AXT-COVERS: getrandom
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_zero_length) {
    unsigned char b[4];
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_getrandom, (long)b, 0, 0), 0);
}
// AXT-TEST: getrandom_fills_exactly_len_bytes_and_varies
// AXT-COVERS: getrandom
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_fills_exactly_len_bytes_and_varies) {
    unsigned char a[80], b[80];
    memset(a, 0, sizeof a); memset(b, 0, sizeof b);
    AXT_ASSERT_EQ(axt_syscall3(AX_SYS_getrandom, (long)a, 64, 0), 64);
    AXT_ASSERT_EQ(axt_syscall3(AX_SYS_getrandom, (long)b, 64, 0), 64);
    for (int i = 64; i < 80; i++) AXT_EXPECT_TRUE(a[i] == 0 && b[i] == 0);   /* nothing past len */
    int zero = 1; for (int i = 0; i < 64; i++) if (a[i]) zero = 0;
    AXT_EXPECT_TRUE(!zero);                            /* 2^-512 chance of a false failure */
    AXT_EXPECT_TRUE(memcmp(a, b, 64) != 0);            /* same bound */
}
// AXT-TEST: getrandom_nonblock
// AXT-COVERS: getrandom
// AXT-ERRNO: getrandom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_nonblock) {
    unsigned char b[16];
    long r = axt_syscall3(AX_SYS_getrandom, (long)b, 16, AX_GRND_NONBLOCK);
    AXT_EXPECT_TRUE(r == 16 || r == -AX_EAGAIN);       /* EAGAIN only if the pool is not ready (T020) */
}
// AXT-TEST: getrandom_insecure_and_random_flags
// AXT-COVERS: getrandom
// AXT-ERRNO: getrandom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_insecure_and_random_flags) {
    unsigned char b[16];
    long r = axt_syscall3(AX_SYS_getrandom, (long)b, 16, AX_GRND_INSECURE);
    AXT_EXPECT_EQ(r, 16);
    r = axt_syscall3(AX_SYS_getrandom, (long)b, 16, AX_GRND_RANDOM | AX_GRND_NONBLOCK);
    AXT_EXPECT_TRUE(r >= 1 || r == -AX_EAGAIN);        /* short reads allowed on the blocking pool */
}
// AXT-TEST: getrandom_bad_flags_einval
// AXT-COVERS: getrandom
// AXT-ERRNO: getrandom=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_bad_flags_einval) {
    unsigned char b[16];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getrandom, (long)b, 16, 0x80), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getrandom, (long)b, 16, 0xffffffffL), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getrandom, (long)b, 16, AX_GRND_RANDOM | AX_GRND_INSECURE), -AX_EINVAL);
}
// AXT-TEST: getrandom_bad_pointer_efault
// AXT-COVERS: getrandom
// AXT-ERRNO: getrandom=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_bad_pointer_efault) {
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getrandom, BAD_PTR, 16, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getrandom, KERNEL_PTR, 16, 0), -AX_EFAULT);
}
// AXT-TEST: getrandom_large_request_progress
// AXT-COVERS: getrandom
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrandom_large_request_progress) {
    static unsigned char big[1000];
    long r = axt_syscall3(AX_SYS_getrandom, (long)big, sizeof big, 0);
    AXT_EXPECT_TRUE(r >= 1 && r <= (long)sizeof big);  /* a short read is legal for > 256 bytes */
}

/* ---------------- not in the AX_LINUX_SYSCALLS subset: skipped with a reason ---------------- */
/* The calls below are not in AX_LINUX_SYSCALLS, so nothing is covered and no AXT-COVERS is given
 * (a skipped test counts as uncovered anyway). One explicit AXT_TEST each so coverage.py can parse them. */
// AXT-TEST: skip_time
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_time) { AXT_SKIP("time not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_ppoll
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_ppoll) { AXT_SKIP("ppoll not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_pselect6
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_pselect6) { AXT_SKIP("pselect6 not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_epoll
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_epoll) { AXT_SKIP("epoll not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_eventfd
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_eventfd) { AXT_SKIP("eventfd not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_timerfd
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_timerfd) { AXT_SKIP("timerfd not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_sysinfo
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_sysinfo) { AXT_SKIP("sysinfo not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_socket
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_socket) { AXT_SKIP("socket not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
// AXT-TEST: skip_socketpair
// AXT-EVIDENCE: NONE (skipped: not in subset)
AXT_TEST(skip_socketpair) { AXT_SKIP("socketpair not in AX_LINUX_SYSCALLS subset (kernel/include/ax/syscall.h)"); }
