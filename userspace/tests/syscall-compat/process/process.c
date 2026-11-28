/* SPDX-License-Identifier: MIT */
/* T014 syscall-compat: process and signal syscalls (L10-W11). One group, one static executable.
 * Uses only SIGUSR1, SIGTERM and SIGKILL. Never raises SIGSEGV/SIGABRT or any core-dumping signal.
 * Subset source: kernel/include/ax/syscall.h. Not in the subset: waitid (skipped). */
#include "axt.h"
#include "axt_linux.h"

#define BAD_PID 0x7ffffff0L
#define SIGMASK(s) (1UL << ((s) - 1))

static long sc_fork(void) { return axt_syscall0(AX_SYS_fork); }
static long wait_pid(long pid, int *st, long opts) { return axt_syscall4(AX_SYS_wait4, pid, (long)st, opts, 0); }
/* child helper: never returns into the runner */
static void child_exit(int code) { axt_exit(code); }
static void sleep_ms(long ms) {
    struct ax_timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    axt_syscall2(AX_SYS_nanosleep, (long)&ts, 0);
}

/* A raw return is not an error when it is outside the -errno window [-4095, -1]. */
static int not_err(long r) { return (unsigned long)r < (unsigned long)-4095L; }
static int sync_fd;
static long mkpipe(int fd[2]) { return axt_syscall1(AX_SYS_pipe, (long)fd); }
static int read1(int fd) { char b; return axt_syscall3(AX_SYS_read, fd, (long)&b, 1) == 1; }
static void write1(int fd) { char b = 'x'; axt_syscall3(AX_SYS_write, fd, (long)&b, 1); }
/* Wait for pid without ever hanging: poll with WNOHANG up to ~10 s, then SIGKILL, reap and FAIL. */
static long wait_bounded(long pid, int *st) {
    for (int i = 0; i < 500; i++) {
        long r = wait_pid(pid, st, AX_WNOHANG);
        if (r != 0) return r;
        sleep_ms(20);
    }
    axt_syscall2(AX_SYS_kill, pid, AX_SIGKILL);
    wait_pid(pid, st, 0);
    AXT_FAIL("child did not finish within 10 s (killed)");
    return -AX_ETIMEDOUT;
}
/* Child idle loop with an iteration cap so a failed kill cannot leak the child: ~10 s, then exit 99. */
static void bounded_idle(void) { for (int i = 0; i < 200; i++) sleep_ms(50); child_exit(99); }

/* ---- identity ---- */
// AXT-TEST: getpid_gettid_main_thread
// AXT-COVERS: getpid,gettid
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getpid_gettid_main_thread) {
    long pid = axt_syscall0(AX_SYS_getpid);
    AXT_EXPECT_TRUE(pid > 0);
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_gettid), pid);
}
// AXT-TEST: getppid_nonnegative
// AXT-COVERS: getppid
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getppid_nonnegative) {
    AXT_EXPECT_TRUE(not_err(axt_syscall0(AX_SYS_getppid)));  /* 0 is valid for init; only -errno is wrong */
}
// AXT-TEST: getppid_is_parent_in_child
// AXT-COVERS: getppid,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
static long parent_pid;
static int child_ppid_is_parent(void) { AXT_EXPECT_EQ(axt_syscall0(AX_SYS_getppid), parent_pid); return 0; }
AXT_TEST(getppid_is_parent_in_child) {
    parent_pid = axt_syscall0(AX_SYS_getpid);
    AXT_EXPECT_CHILD_OK(axt_spawn(child_ppid_is_parent));
}
// AXT-TEST: getpid_differs_in_child
// AXT-COVERS: getpid,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
static int child_pid_differs(void) { AXT_EXPECT_NE(axt_syscall0(AX_SYS_getpid), parent_pid); return 0; }
AXT_TEST(getpid_differs_in_child) {
    parent_pid = axt_syscall0(AX_SYS_getpid);
    long c = axt_spawn(child_pid_differs);
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_NE(c, parent_pid);
    AXT_EXPECT_CHILD_OK(c);
}
// AXT-TEST: uid_gid_consistent
// AXT-COVERS: getuid,geteuid,getgid,getegid
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(uid_gid_consistent) {
    AXT_EXPECT_TRUE(not_err(axt_syscall0(AX_SYS_getuid)));
    AXT_EXPECT_TRUE(not_err(axt_syscall0(AX_SYS_getgid)));
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_geteuid), axt_syscall0(AX_SYS_getuid));
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_getegid), axt_syscall0(AX_SYS_getgid));
}

/* ---- process groups and sessions ---- */
// AXT-TEST: getpgid_self_matches_getpgrp
// AXT-COVERS: getpgid,getpgrp
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getpgid_self_matches_getpgrp) {
    long g = axt_syscall1(AX_SYS_getpgid, 0);
    AXT_EXPECT_TRUE(g > 0);
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_getpgrp), g);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_getpgid, axt_syscall0(AX_SYS_getpid)), g);
}
// AXT-TEST: getpgid_esrch
// AXT-COVERS: getpgid
// AXT-ERRNO: getpgid=ESRCH
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getpgid_esrch) { AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_getpgid, BAD_PID), -AX_ESRCH); }
// AXT-TEST: getsid_self_and_esrch
// AXT-COVERS: getsid
// AXT-ERRNO: getsid=ESRCH
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getsid_self_and_esrch) {
    AXT_EXPECT_TRUE(axt_syscall1(AX_SYS_getsid, 0) > 0);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_getsid, BAD_PID), -AX_ESRCH);
}
// AXT-TEST: setpgid_errors
// AXT-COVERS: setpgid
// AXT-ERRNO: setpgid=EINVAL,ESRCH
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(setpgid_errors) {
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setpgid, 0, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setpgid, BAD_PID, 0), -AX_ESRCH);
}
// AXT-TEST: setsid_new_session_in_child
// AXT-COVERS: setsid,getsid,getpgid,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(setsid_new_session_in_child) {
    long c = sc_fork();
    if (c == 0) {
        long r = axt_syscall0(AX_SYS_setsid), me = axt_syscall0(AX_SYS_getpid);
        child_exit(r == me && axt_syscall1(AX_SYS_getsid, 0) == me && axt_syscall1(AX_SYS_getpgid, 0) == me ? 0 : 1);
    }
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 0);
}
// AXT-TEST: setsid_eperm_for_group_leader
// AXT-COVERS: setsid,setpgid,fork,wait4
// AXT-ERRNO: setsid=EPERM
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(setsid_eperm_for_group_leader) {
    long c = sc_fork();
    if (c == 0) {
        axt_syscall2(AX_SYS_setpgid, 0, 0);               /* become group leader */
        child_exit(axt_syscall0(AX_SYS_setsid) == -AX_EPERM ? 0 : 1);
    }
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 0);
}

/* ---- fork, exit, wait4 ---- */
// AXT-TEST: fork_exit_status_via_exit_group
// AXT-COVERS: fork,exit_group,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(fork_exit_status_via_exit_group) {
    long c = sc_fork();
    if (c == 0) child_exit(42);
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st));
    AXT_EXPECT_EQ(AX_WEXITSTATUS(st), 42);
}
// AXT-TEST: exit_status_via_exit
// AXT-COVERS: fork,exit,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(exit_status_via_exit) {
    long c = sc_fork();
    if (c == 0) { for (;;) axt_syscall1(AX_SYS_exit, 7); }
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st));
    AXT_EXPECT_EQ(AX_WEXITSTATUS(st), 7);
}
// AXT-TEST: exit_code_truncated_to_8_bits
// AXT-COVERS: fork,exit_group,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(exit_code_truncated_to_8_bits) {
    long c = sc_fork();
    if (c == 0) child_exit(0x1ff);
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st));
    AXT_EXPECT_EQ(AX_WEXITSTATUS(st), 0xff);
}
// AXT-TEST: wait4_echild_no_children
// AXT-COVERS: wait4
// AXT-ERRNO: wait4=ECHILD
// AXT-EVIDENCE: HOST-ORACLE
static int child_no_children(void) {   /* a fresh child has no children, whatever earlier tests leaked */
    int st;
    AXT_EXPECT_ERRNO(wait_pid(-1, &st, 0), -AX_ECHILD);
    AXT_EXPECT_ERRNO(wait_pid(-1, &st, AX_WNOHANG), -AX_ECHILD);
    return 0;
}
AXT_TEST(wait4_echild_no_children) {
    AXT_EXPECT_CHILD_OK(axt_spawn(child_no_children));
}
// AXT-TEST: wait4_echild_after_reap_and_bad_pid
// AXT-COVERS: wait4,fork
// AXT-ERRNO: wait4=ECHILD
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(wait4_echild_after_reap_and_bad_pid) {
    long c = sc_fork();
    if (c == 0) child_exit(0);
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_ERRNO(wait_pid(c, &st, 0), -AX_ECHILD);
    AXT_EXPECT_ERRNO(wait_pid(BAD_PID, &st, 0), -AX_ECHILD);
}
// AXT-TEST: wait4_wnohang_running_then_reaped
// AXT-COVERS: wait4,fork,nanosleep
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(wait4_wnohang_running_then_reaped) {
    int p[2];
    AXT_ASSERT_EQ(mkpipe(p), 0);
    long c = sc_fork();
    if (c == 0) { read1(p[0]); child_exit(5); }           /* blocks until the parent writes (or closes) */
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, AX_WNOHANG), 0);       /* child is blocked in read: certainly running */
    write1(p[1]);
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 5);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: wait4_null_status_ok
// AXT-COVERS: wait4,fork
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(wait4_null_status_ok) {
    long c = sc_fork();
    if (c == 0) child_exit(0);
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_wait4, c, 0, 0, 0), c);
}
// AXT-TEST: wait4_any_child_returns_each_child
// AXT-COVERS: wait4,fork
// AXT-ERRNO: wait4=ECHILD
// AXT-EVIDENCE: HOST-ORACLE
static int child_exit1(void) { return 1; }
static int child_exit2(void) { return 2; }
static int child_wait_any(void) {   /* runs in a fresh child so only a and b are its children */
    long a = axt_spawn(child_exit1);
    if (a < 1) { AXT_FAIL("fork failed"); return 1; }
    long b = axt_spawn(child_exit2);
    if (b < 1) { AXT_FAIL("fork failed"); return 1; }
    int st, sum = 0; long r1 = wait_pid(-1, &st, 0);
    AXT_EXPECT_TRUE(r1 == a || r1 == b);
    sum += AX_WEXITSTATUS(st);
    long r2 = wait_pid(-1, &st, 0);
    AXT_EXPECT_TRUE((r2 == a || r2 == b) && r2 != r1);
    sum += AX_WEXITSTATUS(st);
    AXT_EXPECT_EQ(sum, 3);
    AXT_EXPECT_ERRNO(wait_pid(-1, &st, 0), -AX_ECHILD);
    return 0;
}
AXT_TEST(wait4_any_child_returns_each_child) {
    AXT_EXPECT_CHILD_OK(axt_spawn(child_wait_any));
}
// AXT-TEST: wait4_einval_undefined_flags
// AXT-COVERS: wait4,fork
// AXT-ERRNO: wait4=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(wait4_einval_undefined_flags) {
    int p[2];
    AXT_ASSERT_EQ(mkpipe(p), 0);
    long c = sc_fork();
    if (c == 0) { read1(p[0]); child_exit(0); }
    AXT_ASSERT_GE(c, 1);
    int st;
    /* 0x10 and 0x100 are not wait options on Linux (host probe: EINVAL) */
    AXT_EXPECT_ERRNO(wait_pid(c, &st, 0x10 | AX_WNOHANG), -AX_EINVAL);
    AXT_EXPECT_ERRNO(wait_pid(c, &st, 0x100 | AX_WNOHANG), -AX_EINVAL);
    write1(p[1]);
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: wait4_efault_bad_status_pointer
// AXT-COVERS: wait4,fork
// AXT-ERRNO: wait4=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(wait4_efault_bad_status_pointer) {
    long c = sc_fork();
    if (c == 0) child_exit(0);
    AXT_ASSERT_GE(c, 1);
    /* Linux reaps the child anyway; only the return value is asserted. */
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_wait4, c, 1, 0, 0), -AX_EFAULT);
    int st; wait_pid(c, &st, 0);                          /* cleanup, result not asserted */
}

/* ---- execve error paths ---- */
// AXT-TEST: execve_enoent
// AXT-COVERS: execve
// AXT-ERRNO: execve=ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_enoent) {
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)"/nonexistent/axt-no-such", (long)argv, (long)envp), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)"", (long)argv, (long)envp), -AX_ENOENT);
}
// AXT-TEST: execve_efault_bad_path
// AXT-COVERS: execve
// AXT-ERRNO: execve=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_efault_bad_path) {
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, 1, (long)argv, (long)envp), -AX_EFAULT);
}
// AXT-TEST: execve_eacces_directory
// AXT-COVERS: execve
// AXT-ERRNO: execve=EACCES
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_eacces_directory) {
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)"/", (long)argv, (long)envp), -AX_EACCES);
}
// AXT-TEST: execve_enotdir_component
// AXT-COVERS: execve,open,close,unlink
// AXT-ERRNO: execve=ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_enotdir_component) {
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    char p[300];
    AXT_ASSERT_EQ(axt_path(p, sizeof p, "f"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)p, AX_O_CREAT | AX_O_WRONLY, 0600);
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_close, fd);
    char q[320]; int i = 0; while (p[i]) { q[i] = p[i]; i++; } q[i++] = '/'; q[i++] = 'x'; q[i] = 0;
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)q, (long)argv, (long)envp), -AX_ENOTDIR);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)p), 0);
}
// AXT-TEST: execve_eacces_no_exec_bit
// AXT-COVERS: execve,open,close,unlink
// AXT-ERRNO: execve=EACCES
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_eacces_no_exec_bit) {
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    char p[300];
    AXT_ASSERT_EQ(axt_path(p, sizeof p, "data"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)p, AX_O_CREAT | AX_O_WRONLY, 0600);   /* mode 0600: no exec bit */
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_close, fd);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)p, (long)argv, (long)envp), -AX_EACCES);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)p), 0);
}
// AXT-TEST: execve_failure_keeps_process
// AXT-COVERS: execve,getpid
// AXT-ERRNO: execve=ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(execve_failure_keeps_process) {
    /* a failed execve must return to the caller in the same process */
    char *argv[] = { "x", 0 }, *envp[] = { 0 };
    long me = axt_syscall0(AX_SYS_getpid);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_execve, (long)"/nonexistent/axt-no-such", (long)argv, (long)envp), -AX_ENOENT);
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_getpid), me);
}

/* ---- kill and signals (SIGUSR1, SIGTERM, SIGKILL only) ---- */
static volatile long got_sig;
static void on_sig(int s) { got_sig = s; }
__attribute__((naked, used)) static void sig_restorer(void) {
    __asm__ volatile("mov $15, %rax\n syscall\n");         /* rt_sigreturn */
}
static long install(int sig, void (*h)(int)) {
    struct ax_sigaction a = { (void *)h, AX_SA_RESTORER, (void *)sig_restorer, 0 };
    return axt_syscall4(AX_SYS_rt_sigaction, sig, (long)&a, 0, 8);
}
// AXT-TEST: kill_sig0_probe_and_esrch
// AXT-COVERS: kill
// AXT-ERRNO: kill=ESRCH
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(kill_sig0_probe_and_esrch) {
    long me = axt_syscall0(AX_SYS_getpid);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, me, 0), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_kill, BAD_PID, 0), -AX_ESRCH);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_kill, BAD_PID, AX_SIGUSR1), -AX_ESRCH);
}
// AXT-TEST: kill_einval_bad_signal
// AXT-COVERS: kill
// AXT-ERRNO: kill=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(kill_einval_bad_signal) {
    long me = axt_syscall0(AX_SYS_getpid);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_kill, me, 65), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_kill, me, -1), -AX_EINVAL);
}
// AXT-TEST: sigusr1_handler_runs_and_returns
// AXT-COVERS: rt_sigaction,rt_sigreturn,kill
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigusr1_handler_runs_and_returns) {
    got_sig = 0;
    AXT_ASSERT_EQ(install(AX_SIGUSR1, on_sig), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, axt_syscall0(AX_SYS_getpid), AX_SIGUSR1), 0);
    AXT_EXPECT_EQ(got_sig, AX_SIGUSR1);                    /* delivered before kill returns for self-signal */
    AXT_EXPECT_EQ(axt_syscall0(AX_SYS_getpid) > 0, 1);     /* rt_sigreturn restored a working context */
    struct ax_sigaction d = { 0, 0, 0, 0 };
    axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&d, 0, 8);
}
// AXT-TEST: rt_sigaction_returns_old_action
// AXT-COVERS: rt_sigaction
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rt_sigaction_returns_old_action) {
    AXT_ASSERT_EQ(install(AX_SIGUSR1, on_sig), 0);
    struct ax_sigaction old = { (void *)1, 0, 0, 0 };
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, 0, (long)&old, 8), 0);
    AXT_EXPECT_TRUE(old.handler == (void *)on_sig);
    struct ax_sigaction d = { 0, 0, 0, 0 };
    axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&d, 0, 8);
}
// AXT-TEST: rt_sigaction_einval
// AXT-COVERS: rt_sigaction
// AXT-ERRNO: rt_sigaction=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rt_sigaction_einval) {
    struct ax_sigaction a = { (void *)on_sig, AX_SA_RESTORER, (void *)sig_restorer, 0 };
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigaction, AX_SIGKILL, (long)&a, 0, 8), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigaction, AX_SIGSTOP, (long)&a, 0, 8), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigaction, 65, (long)&a, 0, 8), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&a, 0, 4), -AX_EINVAL);
}
// AXT-TEST: sigprocmask_block_defers_delivery
// AXT-COVERS: rt_sigprocmask,rt_sigaction,rt_sigreturn,kill
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigprocmask_block_defers_delivery) {
    got_sig = 0;
    AXT_ASSERT_EQ(install(AX_SIGUSR1, on_sig), 0);
    unsigned long set = SIGMASK(AX_SIGUSR1), old = 0;
    AXT_ASSERT_EQ(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_BLOCK, (long)&set, (long)&old, 8), 0);
    axt_syscall2(AX_SYS_kill, axt_syscall0(AX_SYS_getpid), AX_SIGUSR1);
    AXT_EXPECT_EQ(got_sig, 0);                             /* blocked: not delivered */
    unsigned long cur = 0;
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_BLOCK, 0, (long)&cur, 8), 0);
    AXT_EXPECT_TRUE(cur & set);                            /* mask query shows it blocked */
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_SETMASK, (long)&old, 0, 8), 0);
    AXT_EXPECT_EQ(got_sig, AX_SIGUSR1);                    /* delivered on unblock */
    struct ax_sigaction d = { 0, 0, 0, 0 };
    axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&d, 0, 8);
}
// AXT-TEST: sigprocmask_einval
// AXT-COVERS: rt_sigprocmask
// AXT-ERRNO: rt_sigprocmask=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigprocmask_einval) {
    unsigned long set = SIGMASK(AX_SIGUSR1);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigprocmask, 99, (long)&set, 0, 8), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_BLOCK, (long)&set, 0, 4), -AX_EINVAL);
}
// AXT-TEST: sigkill_cannot_be_blocked
// AXT-COVERS: kill,rt_sigprocmask,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigkill_cannot_be_blocked) {
    int p[2];
    AXT_ASSERT_EQ(mkpipe(p), 0);
    long c = sc_fork();
    if (c == 0) {
        unsigned long set = ~0UL;
        axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_SETMASK, (long)&set, 0, 8);
        write1(p[1]);                                     /* ready: all signals are blocked */
        bounded_idle();
    }
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_TRUE(read1(p[0]));
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, c, AX_SIGKILL), 0);
    int st = -1;
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
    AXT_EXPECT_TRUE(AX_WIFSIGNALED(st));
    AXT_EXPECT_EQ(AX_WTERMSIG(st), AX_SIGKILL);
}
// AXT-TEST: sigterm_default_terminates_child
// AXT-COVERS: kill,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigterm_default_terminates_child) {
    long c = sc_fork();
    if (c == 0) bounded_idle();       /* default disposition; a SIGTERM that arrives first also terminates it */
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, c, AX_SIGTERM), 0);
    int st = -1;
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    AXT_EXPECT_TRUE(AX_WIFSIGNALED(st));
    AXT_EXPECT_EQ(AX_WTERMSIG(st), AX_SIGTERM);
}
// AXT-TEST: sigusr1_handler_in_child_via_kill
// AXT-COVERS: kill,rt_sigaction,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sigusr1_handler_in_child_via_kill) {
    int p[2];
    AXT_ASSERT_EQ(mkpipe(p), 0);
    long c = sc_fork();
    if (c == 0) {
        got_sig = 0;
        if (install(AX_SIGUSR1, on_sig) != 0) child_exit(2);
        write1(p[1]);                                     /* ready: handler installed */
        for (int i = 0; i < 200 && !got_sig; i++) sleep_ms(50);   /* capped at ~10 s */
        child_exit(got_sig == AX_SIGUSR1 ? 0 : 1);
    }
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_TRUE(read1(p[0]));
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, c, AX_SIGUSR1), 0);
    int st = -1;
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 0);
}
// AXT-TEST: sig_ignore_sigusr1
// AXT-COVERS: rt_sigaction,kill,fork,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sig_ignore_sigusr1) {
    long c = sc_fork();
    if (c == 0) {
        struct ax_sigaction a = { (void *)1, 0, 0, 0 };   /* SIG_IGN */
        axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&a, 0, 8);
        axt_syscall2(AX_SYS_kill, axt_syscall0(AX_SYS_getpid), AX_SIGUSR1);
        child_exit(0);                                      /* still alive: ignored */
    }
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 0);
}
// AXT-TEST: rt_sigsuspend_eintr_and_mask_restore
// AXT-COVERS: rt_sigsuspend,rt_sigprocmask,rt_sigaction,kill,fork,wait4
// AXT-ERRNO: rt_sigsuspend=EINTR
// AXT-EVIDENCE: HOST-ORACLE
static int child_sigsuspend(void) {
    /* Runs in a worker so a hang is killed by the parent's wait_bounded. SIGUSR1 is blocked, then it is
     * pending-or-arriving; suspending with an empty mask must run the handler and return -EINTR. */
    got_sig = 0;
    if (install(AX_SIGUSR1, on_sig) != 0) return 2;
    unsigned long blk = SIGMASK(AX_SIGUSR1), empty = 0, old = 0;
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_BLOCK, (long)&blk, (long)&old, 8), 0);
    write1(sync_fd);                                      /* ready: parent may signal now */
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rt_sigsuspend, (long)&empty, 8), -AX_EINTR);
    AXT_EXPECT_EQ(got_sig, AX_SIGUSR1);
    unsigned long cur = 0;
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_rt_sigprocmask, AX_SIG_BLOCK, 0, (long)&cur, 8), 0);
    AXT_EXPECT_TRUE(cur & blk);                           /* the original mask is restored on return */
    return 0;
}
AXT_TEST(rt_sigsuspend_eintr_and_mask_restore) {
    int p[2];
    AXT_ASSERT_EQ(mkpipe(p), 0);
    sync_fd = p[1];
    long c = axt_spawn(child_sigsuspend);
    AXT_ASSERT_GE(c, 1);
    AXT_EXPECT_TRUE(read1(p[0]));
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_kill, c, AX_SIGUSR1), 0);
    int st = -1;
    AXT_EXPECT_EQ(wait_bounded(c, &st), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 0);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: rt_sigsuspend_errors
// AXT-COVERS: rt_sigsuspend
// AXT-ERRNO: rt_sigsuspend=EINVAL,EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rt_sigsuspend_errors) {
    unsigned long m = 0;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rt_sigsuspend, (long)&m, 4), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rt_sigsuspend, 1, 8), -AX_EFAULT);
}
// AXT-TEST: waitid_not_in_subset
// AXT-COVERS: waitid
// AXT-EVIDENCE: NONE (skipped)
AXT_TEST(waitid_not_in_subset) { AXT_SKIP("waitid (247) not in the subset in syscall.h"); }
// AXT-TEST: tkill_tgkill_self_delivery
// AXT-COVERS: tkill,tgkill,rt_sigaction,rt_sigreturn,getpid,gettid
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(tkill_tgkill_self_delivery) {
    long pid = axt_syscall0(AX_SYS_getpid), tid = axt_syscall0(AX_SYS_gettid);
    AXT_ASSERT_EQ(install(AX_SIGUSR1, on_sig), 0);
    got_sig = 0;
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_tgkill, pid, tid, AX_SIGUSR1), 0);
    AXT_EXPECT_EQ(got_sig, AX_SIGUSR1);                    /* self-directed: delivered before return */
    got_sig = 0;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_tkill, tid, AX_SIGUSR1), 0);
    AXT_EXPECT_EQ(got_sig, AX_SIGUSR1);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_tgkill, pid, tid, 0), 0);   /* signal 0 probes only */
    struct ax_sigaction d = { 0, 0, 0, 0 };
    axt_syscall4(AX_SYS_rt_sigaction, AX_SIGUSR1, (long)&d, 0, 8);
}
// AXT-TEST: tkill_tgkill_errors
// AXT-COVERS: tkill,tgkill
// AXT-ERRNO: tgkill=ESRCH,EINVAL;tkill=ESRCH,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(tkill_tgkill_errors) {
    long pid = axt_syscall0(AX_SYS_getpid), tid = axt_syscall0(AX_SYS_gettid);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_tgkill, pid, BAD_PID, 0), -AX_ESRCH);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_tgkill, BAD_PID, tid, 0), -AX_ESRCH);   /* tid not in that group */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_tgkill, pid, tid, 65), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_tgkill, 0, tid, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_tgkill, pid, 0, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_tkill, BAD_PID, 0), -AX_ESRCH);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_tkill, tid, 65), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_tkill, 0, 0), -AX_EINVAL);
}

/* ---- vfork / clone ---- */
// AXT-TEST: vfork_child_exit_status
// AXT-COVERS: clone,exit_group,wait4
// AXT-EVIDENCE: HOST-ORACLE
/* clone(CLONE_VFORK|CLONE_VM|SIGCHLD) on the child's OWN stack. The syscall and the child's exit_group are
 * one asm block: the child runs no C code, so nothing can spill onto memory the parent still uses.
 * The exit code is held in rbx, which the syscall instruction preserves. */
static char vfork_stack[4096] __attribute__((aligned(16)));
static long vfork_exit_child(int code) {
    long r = 56;                                           /* clone */
    __asm__ volatile(
        "xor %%r10d, %%r10d\n\t"
        "xor %%r8d, %%r8d\n\t"
        "syscall\n\t"
        "test %%rax, %%rax\n\t"
        "jnz 1f\n\t"
        "mov %%ebx, %%edi\n\t"
        "mov $231, %%eax\n\t"                            /* exit_group; never returns */
        "syscall\n\t"
        "1:\n\t"
        : "+a"(r)
        : "D"((long)(AX_CLONE_VM | 0x4000 | AX_SIGCHLD)), "S"((long)(vfork_stack + sizeof vfork_stack)),
          "d"(0L), "b"((long)code)
        : "rcx", "r11", "r8", "r10", "memory", "cc");
    return r;
}
AXT_TEST(vfork_child_exit_status) {
    long c = vfork_exit_child(9);                          /* 0x4000 = CLONE_VFORK */
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 9);
}
// AXT-TEST: clone_sigchld_like_fork
// AXT-COVERS: clone,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(clone_sigchld_like_fork) {
    /* clone(SIGCHLD, 0, ...) with a fresh stack pointer 0 (copy of caller stack) behaves like fork */
    long c = axt_syscall5(AX_SYS_clone, AX_SIGCHLD, 0, 0, 0, 0);
    if (c == 0) child_exit(3);
    AXT_ASSERT_GE(c, 1);
    int st = -1;
    AXT_EXPECT_EQ(wait_pid(c, &st, 0), c);
    AXT_EXPECT_TRUE(AX_WIFEXITED(st) && AX_WEXITSTATUS(st) == 3);
}

/* ---- uname, rlimits ---- */
// AXT-TEST: uname_fields
// AXT-COVERS: uname
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(uname_fields) {
    struct ax_utsname u;
    for (unsigned i = 0; i < sizeof u; i++) ((char *)&u)[i] = 0x7f;
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_uname, (long)&u), 0);
    AXT_EXPECT_TRUE(u.sysname[0] != 0);
    AXT_EXPECT_TRUE(u.machine[0] != 0);
    AXT_EXPECT_EQ(axt_strcmp(u.machine, "x86_64"), 0);
    AXT_EXPECT_EQ(u.sysname[AX_UTS_LEN], 0);               /* every field is NUL terminated */
    AXT_EXPECT_EQ(u.nodename[AX_UTS_LEN], 0);
    AXT_EXPECT_EQ(u.release[AX_UTS_LEN], 0);
    AXT_EXPECT_EQ(u.version[AX_UTS_LEN], 0);
    AXT_EXPECT_EQ(u.machine[AX_UTS_LEN], 0);
}
// AXT-TEST: uname_efault
// AXT-COVERS: uname
// AXT-ERRNO: uname=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(uname_efault) { AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_uname, 1), -AX_EFAULT); }
// AXT-TEST: getrlimit_nofile
// AXT-COVERS: getrlimit
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrlimit_nofile) {
    struct ax_rlimit r = { 0, 0 };
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, (long)&r), 0);
    AXT_EXPECT_TRUE(r.rlim_cur > 0 && r.rlim_cur <= r.rlim_max);
}
// AXT-TEST: getrlimit_errors
// AXT-COVERS: getrlimit
// AXT-ERRNO: getrlimit=EINVAL,EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getrlimit_errors) {
    struct ax_rlimit r;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getrlimit, 9999, (long)&r), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, 1), -AX_EFAULT);
}
// AXT-TEST: setrlimit_lower_then_getrlimit
// AXT-COVERS: setrlimit,getrlimit,prlimit64
// AXT-EVIDENCE: HOST-ORACLE
static int child_setrlimit(void) {   /* a child, so the changed limit never leaks into later tests */
    struct ax_rlimit r = { 0, 0 }, n, g = { 0, 0 };
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, (long)&r), 0);
    n.rlim_max = r.rlim_max;
    n.rlim_cur = r.rlim_cur > 64 ? 64 : r.rlim_cur;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_setrlimit, AX_RLIMIT_NOFILE, (long)&n), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, (long)&g), 0);
    AXT_EXPECT_TRUE(g.rlim_cur == n.rlim_cur && g.rlim_max == n.rlim_max);
    struct ax_rlimit pg = { 0, 0 };                       /* prlimit64 must report the same values */
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_prlimit64, 0, AX_RLIMIT_NOFILE, 0, (long)&pg), 0);
    AXT_EXPECT_TRUE(pg.rlim_cur == n.rlim_cur && pg.rlim_max == n.rlim_max);
    return 0;
}
AXT_TEST(setrlimit_lower_then_getrlimit) {
    AXT_EXPECT_CHILD_OK(axt_spawn(child_setrlimit));
}
// AXT-TEST: setrlimit_errors
// AXT-COVERS: setrlimit
// AXT-ERRNO: setrlimit=EINVAL,EFAULT,EPERM
// AXT-EVIDENCE: HOST-ORACLE
static int child_setrlimit_errors(void) {
    struct ax_rlimit r = { 0, 0 }, bad;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, (long)&r), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setrlimit, 9999, (long)&r), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setrlimit, AX_RLIMIT_NOFILE, 1), -AX_EFAULT);
    if (r.rlim_max == 0 || r.rlim_max == ~0UL) return 0;      /* cur > max needs a finite max */
    bad.rlim_cur = r.rlim_max + 1; bad.rlim_max = r.rlim_max;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setrlimit, AX_RLIMIT_NOFILE, (long)&bad), -AX_EINVAL);
    /* Raising the hard limit needs privilege. Host-verified as an unprivileged user only (root has
     * CAP_SYS_RESOURCE and succeeds), so it is asserted only when euid != 0. */
    if (axt_syscall0(AX_SYS_geteuid) != 0) {
        struct ax_rlimit low = { 32, 32 }, up = { 32, 64 };
        AXT_EXPECT_EQ(axt_syscall2(AX_SYS_setrlimit, AX_RLIMIT_NOFILE, (long)&low), 0);
        AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_setrlimit, AX_RLIMIT_NOFILE, (long)&up), -AX_EPERM);
    }
    return 0;
}
AXT_TEST(setrlimit_errors) {
    AXT_EXPECT_CHILD_OK(axt_spawn(child_setrlimit_errors));
}
// AXT-TEST: prlimit64_matches_getrlimit_and_errors
// AXT-COVERS: prlimit64,getrlimit
// AXT-ERRNO: prlimit64=ESRCH,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(prlimit64_matches_getrlimit_and_errors) {
    struct ax_rlimit a = { 0, 0 }, b = { 1, 1 };
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_getrlimit, AX_RLIMIT_NOFILE, (long)&a), 0);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_prlimit64, 0, AX_RLIMIT_NOFILE, 0, (long)&b), 0);
    AXT_EXPECT_TRUE(a.rlim_cur == b.rlim_cur && a.rlim_max == b.rlim_max);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_prlimit64, BAD_PID, AX_RLIMIT_NOFILE, 0, (long)&b), -AX_ESRCH);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_prlimit64, 0, 9999, 0, (long)&b), -AX_EINVAL);
}
