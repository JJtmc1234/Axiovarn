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

## Reproduce run-host.sh from a clean checkout

`run-host.sh` only runs binaries that already exist. `make userspace` does NOT
build the tests: today it builds musl only (`userspace: $(AX_MUSL_LIBC)` in
`userspace/Makefile.inc`). Without a build, `run-host.sh` prints one
`MISSING build/<name>` line per test (hello, argv_env, malloc_free, string,
errno_test, stdio), then `FAILURES`, and exits 1.

Needs on the host: clang with lld and llvm-ar, curl, sha256sum/sha512sum, make
(gpg optional: if present the musl signature is checked too). Run everything
from the repository root (`BUILD` below is an absolute path).

    # 1. musl 1.2.6 sysroot (pinned in userspace/musl/VERSION). Network is needed
    #    once: fetch.sh downloads musl.libc.org/releases/musl-1.2.6.tar.gz and
    #    verifies sha256 + sha512 (+ GPG) before extracting; never commit tarballs.
    #    The sysroot lands in $BUILD/userspace/musl/sysroot (lib/libc.a crt1.o crti.o crtn.o).
    export BUILD=$PWD/build
    sh userspace/musl/fetch.sh && userspace/musl/build.sh      # same as `make musl`

    # 2. build the tests against it (static, non-PIE, clang --target=x86_64-unknown-linux-musl)
    S=$BUILD/userspace/musl/sysroot; O=$BUILD/userspace/tests-host
    make -C userspace/tests OUT=$O CC=clang \
      CFLAGS="--target=x86_64-unknown-linux-musl -nostdinc -isystem $S/include -O2 -Wall -Wextra -static -nostdlib -fno-pie -fuse-ld=lld" \
      LDLIBS="$S/lib/crt1.o $S/lib/crti.o $S/lib/libc.a $S/lib/crtn.o"

    # 3. run (BUILD names the directory that holds the built tests)
    BUILD=$O userspace/tests/run-host.sh

Expected: six suites (hello 2/0/0, argv_env 9/0/0, malloc_free 9/0/0, string
14/0/0, errno 9/0/0, stdio 5/0/0 pass/fail/skip), then the `== sigstatus`
lines (abort 0x0006, raise(SIGABRT) 0x0006, SIGSEGV 0x000b, SIGQUIT 0x0003),
then `ALL OK`, exit 0. `sigstatus` crashes children on purpose, after setting
PR_SET_DUMPABLE 0, so `coredumpctl list` must not grow.

What was actually verified (W07, 2026-11-28, HOST only): steps 2 and 3 from a
fresh `git worktree` of main 89fe716 (scratch under ~/.cache/axiovarn/L05-W07),
using musl 1.2.6 sysroot libc.a sha256
7eac7bd5f8faf695456c5c0cd3b80f79658f9a374f4aa8718eca1b7c53674f8b placed at
`$BUILD/userspace/musl/sysroot`: the make step took 0.46 s with 0 warnings,
run-host.sh 0.015 s, output as above, `coredumpctl list | wc -l` 231 before and
231 after. NOT verified by W07: step 1 (fetch + build of musl). That
download-and-build was denied by W07's session permission check, so its time and
network behaviour are unmeasured here; the sysroot above is the copy of W03's
reproducible 1.2.6 build (same libc.a hash W03/L05 report). Whoever runs step 1
should compare `sha256sum $S/lib/libc.a` with the hash above.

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
