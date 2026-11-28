/* SPDX-License-Identifier: MIT */
/* Axiovarn init (PID 1). Original code.
 *
 * Opens the console, starts the shell, reaps every child, restarts the shell
 * when it exits, and prints a clear message when something is wrong.
 * PID 1 must never exit, so every failure path ends in a wait/sleep loop.
 *
 * Syscalls used: open close read write ioctl dup2 nanosleep fork execve
 * exit wait4 setsid clock_gettime.  No libc.
 */
#include "sys.h"

#define CONSOLE_PATH "/dev/console"
#define SHELL_PATH   "/bin/sh"

/* Test mode: if TEST_MARKER exists in the rootfs, fork+exec the userspace test runner instead of the
 * shell, print its status, and power off. Meant for the QEMU boot test; absent in a normal rootfs. */
#define TEST_MARKER_PATH "/etc/axv-test-mode"
#define RUNNER_PATH      "/tests/axv-run-tests"
#define NR_reboot_       169            /* Linux x86-64 reboot(2); not yet in W01's table */
#define REBOOT_MAGIC1    0xfee1dead
#define REBOOT_MAGIC2    0x28121969
#define REBOOT_POWER_OFF 0x4321fedc

#define FAST_EXIT_NSEC  1000000000L  /* shell living < 1 s counts as a fast exit */
#define MAX_BACKOFF_S   8

static ul slen(const char *s) { ul n = 0; while (s[n]) n++; return n; }

static void say(int fd, const char *s) { sc3(NR_write, fd, (sl)s, (sl)slen(s)); }

/* Message goes to console if open, else stderr (fd 2) if it exists. */
static int have_console;      /* console opened as fds 0-2 */
#define OUTFD (have_console ? 1 : 2)
static const char *console_path = CONSOLE_PATH;
static const char *shell_path = SHELL_PATH;
static const char *marker_path = TEST_MARKER_PATH;
static const char *runner_path = RUNNER_PATH;
static void msg(const char *s)
{
	say(OUTFD, "init: ");
	say(OUTFD, s);
	say(OUTFD, "\n");
}

static void num(char *buf, long v)   /* tiny itoa for error codes */
{
	char t[24]; int i = 0, j = 0;
	if (v < 0) { buf[j++] = '-'; v = -v; }
	do { t[i++] = '0' + v % 10; v /= 10; } while (v);
	while (i) buf[j++] = t[--i];
	buf[j] = 0;
}

static void msg_err(const char *what, sl err)
{
	char n[24]; num(n, err);
	say(OUTFD, "init: ");
	say(OUTFD, what);
	say(OUTFD, " (errno ");
	say(OUTFD, n);
	say(OUTFD, ")\n");
}

static void sleep_s(long s)
{
	struct ts t = { s, 0 };
	while (sc4(NR_nanosleep, (sl)&t, (sl)&t, 0, 0) == -EINTR) ;
}

static sl now_ns(void)
{
	struct ts t;
	if (sc4(NR_clock_gettime, 1 /* CLOCK_MONOTONIC */, (sl)&t, 0, 0) < 0) return 0;
	return t.sec * 1000000000L + t.nsec;
}

/* Open the console as fds 0,1,2. Returns 0 on success, -errno on failure. */
static sl open_console(void)
{
	sl fd = sc3(NR_open, (sl)console_path, O_RDWR | O_NOCTTY, 0);
	if (fd < 0) return fd;
	for (int i = 0; i < 3; i++)
		if (i != fd) sc3(NR_dup2, fd, i, 0);
	if (fd > 2) sc3(NR_close, fd, 0, 0);
	have_console = 1;
	return 0;
}

/* Exec failures are reported over a close-on-exec pipe so they cannot be confused
 * with the shell's own exit status: the pipe closes silently if execve succeeds,
 * otherwise the child writes -errno into it. */
static int errpipe[2];
static const char *exec_path;      /* what child() execs: shell or test runner */

/* Child: new session, console as controlling tty (best effort), exec shell. */
static void child(char **argv, char **envp)
{
	sc3(NR_setsid, 0, 0, 0);
	sc3(NR_ioctl, 0, TIOCSCTTY, 1);       /* failure tolerated: no tty yet */
	sl e = sc3(NR_execve, (sl)exec_path, (sl)argv, (sl)envp);
	sc3(NR_write, errpipe[1], (sl)&e, (sl)sizeof e);
	sc3(NR_exit, 127, 0, 0);
}

/* Returns the child's pid (or -errno). *exec_err = 0, or -errno if execve failed. */
static sl spawn(const char *path, char **argv, char **envp, sl *exec_err)
{
	exec_path = path;
	*exec_err = 0;
	if (sc3(NR_pipe2, (sl)errpipe, O_CLOEXEC, 0) < 0) { errpipe[0] = errpipe[1] = -1; }
	sl pid = sc3(NR_fork, 0, 0, 0);
	if (pid == 0) child(argv, envp);
	if (errpipe[1] >= 0) sc3(NR_close, errpipe[1], 0, 0);
	if (pid > 0 && errpipe[0] >= 0) {
		sl e = 0;
		sl n;
		while ((n = sc3(NR_read, errpipe[0], (sl)&e, (sl)sizeof e)) == -EINTR) ;
		if (n == (sl)sizeof e) *exec_err = e;
	}
	if (errpipe[0] >= 0) sc3(NR_close, errpipe[0], 0, 0);
	return pid;
}

static void reap_loop_forever(void)   /* PID 1 must not exit */
{
	int st;
	for (;;) {
		sl r = sc4(NR_wait4, -1, (sl)&st, 0, 0);
		if (r < 0) sleep_s(5);
	}
}

#ifdef INIT_HOSTTEST
/* Hosttest bounds the run: INIT_MAX_RESPAWNS env-less via argv: init-hosttest N script */
static long max_spawns = 0;
static int  spawns = 0;
#endif

static void print_num(const char *pre, long v, const char *post)
{
	char n[24]; num(n, v);
	say(OUTFD, pre); say(OUTFD, n); say(OUTFD, post);
}

static int file_exists(const char *path)
{
	sl fd = sc3(NR_open, (sl)path, 0 /* O_RDONLY */, 0);
	if (fd < 0) return 0;
	sc3(NR_close, fd, 0, 0);
	return 1;
}

/* Run the test runner once, wait for it, report, stop. Returns only in the host test build. */
static void test_mode(char **envp)
{
	static char *rargv[] = { "axv-run-tests", 0 };
	sl exec_err;
	msg("test mode: running " RUNNER_PATH);
	sl pid = spawn(runner_path, rargv, envp, &exec_err);
	long status = 127;
	if (pid < 0) msg_err("fork failed", -pid);
	else if (exec_err) msg_err("cannot execute test runner", -exec_err);
	if (pid > 0) {
		int st = 0;
		for (;;) {
			sl r = sc4(NR_wait4, -1, (sl)&st, 0, 0);
			if (r == pid) { status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st); break; }
			if (r == -EINTR) continue;
			if (r == -ECHILD) break;
			if (r < 0) sleep_s(1);
		}
	}
	print_num("AXV-TEST init.runner_status=", status, "\n");
#ifdef INIT_HOSTTEST
	sc3(NR_exit, (int)status, 0, 0);     /* never power off the host */
#else
	sc4(NR_reboot_, REBOOT_MAGIC1, REBOOT_MAGIC2, REBOOT_POWER_OFF, 0);
	msg("power off failed; halting (PID 1 never exits)");
	reap_loop_forever();
#endif
}

static void start(int argc, char **argv, char **envp)
{
	static char *shargv[8];
	static char *shenv[] = { "PATH=/bin:/sbin:/usr/bin:/usr/sbin", "HOME=/", "TERM=linux", 0 };
	(void)argc; (void)argv;
	shargv[0] = "-sh"; shargv[1] = 0;     /* leading '-' = login shell */
	(void)envp;
#ifdef INIT_HOSTTEST
	/* init-hosttest <maxspawns> <script> [console-file] : <script> is the "shell" */
		if (argv[1] && argv[2] && argv[3]) console_path = argv[3];
		if (argv[1] && argv[2] && argv[3] && argv[4]) shell_path = argv[4];
		if (argv[5]) marker_path = argv[5];
		if (argv[5] && argv[6]) runner_path = argv[6];
		/* test only: become a subreaper so orphans reparent to us like they do to PID 1 */
		sc3(157 /* prctl */, 36 /* PR_SET_CHILD_SUBREAPER */, 1, 0);
	{
		long n = 0; const char *p = argv[1];
		while (p && *p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
		max_spawns = n;
		shargv[0] = "sh"; shargv[1] = "-c"; shargv[2] = argv[2]; shargv[3] = 0;
	}
#endif

	sl e = open_console();
	if (e < 0) {
		msg_err("cannot open console", -e);
		msg("no terminal available; will retry every 5 s");
	}

	if (have_console && file_exists(marker_path)) test_mode(shenv);

	long backoff = 0;
	for (;;) {
		if (!have_console && open_console() == 0) msg("console opened");
		if (!have_console) { sleep_s(5); continue; }

		sl t0 = now_ns();
		sl exec_err;
		sl pid = spawn(shell_path, shargv, shenv, &exec_err);
		if (pid < 0) {
			msg_err("fork failed", -pid);
			sleep_s(2);
			continue;
		}
#ifdef INIT_HOSTTEST
		spawns++;
#endif
		/* Reap everything (orphans reparent to us) until the shell itself exits. */
		int st = 0;
		for (;;) {
			sl r = sc4(NR_wait4, -1, (sl)&st, 0, 0);
			if (r == pid) break;
			if (r == -EINTR) continue;
			if (r == -ECHILD) break;       /* shell vanished, nothing to wait for */
			if (r < 0) { sleep_s(1); }
		}

		if (exec_err) {
			msg_err("cannot execute " SHELL_PATH, -exec_err);
			/* keep retrying: rootfs may be fixed or mounted later */
		} else if (WIFEXITED(st)) {
			msg("shell exited, restarting");
		} else {
			msg("shell killed by signal, restarting");
		}

#ifdef INIT_HOSTTEST
		{ char b[24]; say(1, "AXV-INIT-TEST: spawn "); num(b, spawns); say(1, b);
		  say(1, " status "); num(b, st); say(1, b); say(1, "\n"); }
		if (max_spawns && spawns >= max_spawns) sc3(NR_exit, 0, 0, 0);
		(void)backoff; (void)t0;
#else
		/* Respawn throttle: fast repeated exits back off 1,2,4,8 s. */
		if (now_ns() - t0 < FAST_EXIT_NSEC) {
			backoff = backoff ? (backoff * 2 > MAX_BACKOFF_S ? MAX_BACKOFF_S : backoff * 2) : 1;
			sleep_s(backoff);
		} else backoff = 0;
#endif
	}
	reap_loop_forever();
}

/* Raw entry: no libc, so read argc/argv/envp from the initial stack. */
__attribute__((used, noreturn)) static void c_start(ul *sp)
{
	int argc = (int)sp[0];
	char **argv = (char **)(sp + 1);
	char **envp = argv + argc + 1;
	start(argc, argv, envp);
	for (;;) sc3(NR_exit, 0, 0, 0);
}

__asm__(".text\n.globl _start\n_start:\n"
	"\txor %ebp,%ebp\n\tmov %rsp,%rdi\n\tand $-16,%rsp\n\tcall c_start\n\thlt\n");
