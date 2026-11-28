<!-- SPDX-License-Identifier: MIT -->
# process group: QEMU readiness (L10-W11)

Evidence label for everything below: SOURCE-READING of main at the time of writing
(kernel/syscall/handlers.c, kernel/syscall/ops_wire.c, tests/qemu/syscall-ring3/selftest.c).
Nothing here was run in QEMU. It is a prediction, not a result.

## Can the group run on the QEMU userspace today? No.
1. There is no way to start a static ELF in ring 3 yet. The syscall-ring3 selftest runs hand-written
   assembly with stubbed fork/wait4 ("cooperative fork scaffolding", no scheduler, no copy-on-write).
2. `kernel/syscall/ops_wire.c` compiles to nothing until `<ax/proc.h>` exists (file absent), so fork,
   clone, vfork, wait4, execve, exit, getpid and getppid have no real backend (they return ENOSYS
   without an ops table).
3. The group needs fork in nearly every case and a scratch directory (mkdir/rmdir) from the runner.

## Not registered in the dispatcher on main (would return ENOSYS)
kill, getrlimit, prlimit64, setrlimit, rt_sigsuspend, setpgid, getpgid, getpgrp, setsid, getsid, gettid, rt_sigreturn, nanosleep.
Tests blocked by these: all kill/signal-delivery tests, all pgrp/session tests, gettid, rlimit tests,
every test that uses sleep_ms (nanosleep).
Note: `sleep_ms` (nanosleep) is also used by the bounded child loops and `wait_bounded`. With nanosleep
unregistered (ENOSYS) these loops do not sleep and spin until their iteration caps (200 and 500 iterations),
so a hang is still bounded, but the caps no longer mean about 10 s of wall time.

## Registered with real or stub behavior
- uname: real (fills Axiovarn / x86_64). `uname_fields` and `uname_efault` should pass once a ring 3 runner exists.
- rt_sigaction / rt_sigprocmask: validating STUBS (accept, no delivery, old action/mask returned as zero).
  `rt_sigaction_einval` and `sigprocmask_einval` should pass. `rt_sigaction_returns_old_action`,
  `sigusr1_handler_runs_and_returns`, `sigprocmask_block_defers_delivery` and the child signal tests
  will FAIL against these stubs, which is correct: they are real gaps, not test problems.
- getuid/geteuid/getgid/getegid: registered; `uid_gid_consistent` should pass.

## Conclusion
Runnable on QEMU now: none as a group. Re-evaluate when (a) an init/ELF runner exists, (b) `<ax/proc.h>`
lands, (c) W10's run-qemu.sh exists. Expect first-run failures on the stubbed signal tests and the ENOSYS
syscalls above; those failures would be genuine findings for L05.

Update for the clean2 base: rt_sigsuspend and setrlimit are now in main's subset and have real tests
(rt_sigsuspend_*, setrlimit_*). Neither has a REG() in kernel/syscall on this base (SOURCE-READING), so on
Axiovarn they would honestly fail with ENOSYS, as would the other unregistered calls above.
