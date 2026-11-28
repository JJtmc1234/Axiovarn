<!-- SPDX-License-Identifier: MIT -->
# userspace/tests

AXV-TEST programs for Axiovarn userspace (marker format: docs/DECISIONS.md).
Status: HOST-TESTED on musl 1.2.6 (static, clang). NOT QEMU-TESTED.

## Files
- `hello argv_env malloc_free string errno_test stdio` (.c): the test programs.
- `runner.c` -> `axv-run-tests`: runs all six and validates their markers.
- `run-host.sh`: host proof (own marker validator). `runner-negtest.sh`: proves
  the runner FAILs bad children. `place.sh`: copies the binaries into
  `$BUILD/userspace/tests` so the rootfs glob packs them as `/tests/*`.
- `sigstatus.c`: host wait-status oracle for deliberately crashing children
  (abort 0x0006, raise(SIGABRT) 0x0006, SIGSEGV 0x000b, SIGQUIT 0x0003). Every
  crashing child sets and verifies `PR_SET_DUMPABLE 0` first, so no core dump or
  systemd-coredump entry is created; never add a crashing test without that.
  Run by `run-host.sh`; not placed in `/tests` (the QEMU runner does not run it).
- `syscall-inventory`: strace union, output in docs/SYSCALL-INVENTORY.md.

## How init / the kernel side runs it
1. rootfs contains `/tests/axv-run-tests` and the six test binaries beside it
   (all static non-PIE ELF), plus a console on fd 0/1/2.
2. Init (or a test-boot init) does `execve("/tests/axv-run-tests", {"axv-run-tests", NULL}, env)`.
   Optional argv[1] = directory (default `/tests`). It supplies each test's
   own args/env itself (argv_env gets `a b` and AXV_VAR=hello); init passes nothing.
3. The runner needs: pipe, fork, dup2, close, execve, read, write, wait4,
   rt_sigprocmask (musl fork), plus the tests' own: arch_prctl brk ioctl mmap
   munmap open set_tid_address writev unlink. 19 in total (docs/SYSCALL-INVENTORY.md).
   `ioctl` may return ENOTTY. `unlink` and `open` are only exercised by
   `errno_test` (a failing open) and by `stdio` file_roundtrip, which is
   skipped unless AXV_TMPFILE is set (it is not set by the runner).
4. Init waits for the runner, prints `AXV-TEST init.runner_status=<n>` (the
   runner's exit status: 0 = all passed, 1 = anything failed) and powers off
   with reboot(2) (nr 169; W08's init test mode, agent/L05-W08 4278b4c).
   reboot is therefore one more syscall for the kernel, but it is init's, not
   the runner's or the tests'.

## What overall pass looks like (serial console)
Each test prints its own block; the runner brackets them:

    AXV-TEST BEGIN runner
    AXV-TEST BEGIN hello
    AXV-TEST PASS hello.write_count
    ...
    AXV-TEST END hello pass=2 fail=0 skip=0
    AXV-TEST PASS runner.hello
    ... (argv_env, malloc_free, string, errno_test, stdio, same shape)
    AXV-TEST END runner pass=6 fail=0 skip=0

A pass is ALL of: the line `AXV-TEST END runner pass=6 fail=0 skip=0`; no
`AXV-TEST FAIL` line anywhere; then, after it, `AXV-TEST init.runner_status=0`;
then a clean poweroff (QEMU exits, no panic, no timeout). The runner END is
no longer the last line: the init line follows it. `init.runner_status` is not
an AXV-TEST PASS/FAIL case line, so the marker validator rules for the suites
and the runner are unchanged. A reason line such as
`runner: <name> invalid: <why>` always precedes a `FAIL runner.<name>`.
Per-suite END counts on glibc/musl hosts: hello 2/0/0, argv_env 9/0/0,
malloc_free 9/0/0, string 14/0/0, errno 9/0/0, stdio 5/0/0 (pass/fail/skip);
if a count is lower in QEMU, a check is missing or skipped, which is a finding.
Missing marker, crash, wrong counts or a silent exit are FAIL, never PASS.

## Not covered
No test of fork/clone from user code beyond the runner, signals, threads or
a writable filesystem. The runner does not parse stderr (child stderr goes to
the console unmodified).
