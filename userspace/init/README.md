<!-- SPDX-License-Identifier: MIT -->
# init (PID 1)

Original MIT code, freestanding (no libc), x86-64, Linux-compatible syscall numbers.
Opens `/dev/console` as fds 0-2, starts `/bin/sh` as a login shell in a new session,
reaps all children (orphans reparent to PID 1), restarts the shell when it exits
(back-off 1,2,4,8 s for fast repeated exits), prints clear messages for: console
missing (retries every 5 s), shell not executable (exit 127), fork failure, shell exit.
PID 1 never exits.

Syscalls: open close read write ioctl dup2 nanosleep fork execve exit wait4 setsid
clock_gettime. Numbers and errnos come from `kernel/include/ax/syscall.h` (W01, a0ebb56). (`read` is defined but unused.)

Build/test: `make -f userspace/init/Makefile.inc init-check`.

Note: init uses the legacy syscalls open, dup2 and fork (all in W01's ABI). If the ABI drops them
for openat/dup3/clone, update `sys.h` and the call sites.

## Test status
- HOST-TESTED: `init-hosttest` (compile flag `-DINIT_HOSTTEST`, console is a file, shell is
  `sh -c <script>`), as a normal process on Mother's host, never as PID 1.
- NOT QEMU-TESTED. No kernel syscall layer or ELF loader exists yet (T008).
- NOT TESTED as real PID 1: TIOCSCTTY on a real tty, back-off timing, `/dev/console`.
- The production binary builds but only the test variant was run.
