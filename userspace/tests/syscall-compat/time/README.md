<!-- SPDX-License-Identifier: MIT -->
# syscall-compat: time group (T014, L10-W14)

Source: `time.c`, one static freestanding executable built with `framework/common.sh` flags.
Covers (subset entries of `kernel/include/ax/syscall.h`): clock_gettime, clock_getres, gettimeofday,
nanosleep, clock_nanosleep, poll and select on pipes, sched_yield, getrusage, getrandom.
Also uses pipe2, fork, wait4 (poll wake-up test; skipped if fork returns ENOSYS).

Evidence: HOST-ORACLE (static binary on host Linux via framework/run-host.sh, 5 runs, 49 pass / 9 skip / 0 fail). Not run under QEMU; see QEMU-READINESS.md (SOURCE-READING).

Scope notes
- Wall clock (CLOCK_REALTIME, gettimeofday) is only checked for layout and ranges, not value (RTC is T024).
- getrandom checks length, flags, EFAULT only, not entropy quality (T020).
- Upper timing bounds are >= 1 s; lower bounds ("sleeps at least") are exact.
- Constants missing from abi_types.h come from framework/axt_linux.h (stopgap).

## Not in the subset, skipped (list for W15)
These tests exist only as `AXT_SKIP` entries with a reason: `time` (201), `ppoll`, `pselect6`,
`epoll_*`, `eventfd`, `timerfd`, `sysinfo`, `socket`, `socketpair`. Add real tests when any of them
joins `AX_LINUX_SYSCALLS`. Until then the dispatcher should return -ENOSYS for them.

## Host-oracle findings (Linux behaviour that tests must not assume)
- `select` with a made-up large fd (e.g. 1000) whose bit is set returns 0, not EBADF: Linux clamps
  `n` to the fd table size. EBADF needs a just-closed low fd. The test uses that.
- `select` with `tv_usec = 1000000` on `n = 0` returns 0 on Linux, not EINVAL; not asserted.
