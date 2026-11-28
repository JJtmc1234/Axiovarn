<!-- SPDX-License-Identifier: MIT -->
# QEMU readiness of the time group (L10-W14, T014)

Evidence label: SOURCE-READING. Nothing here was run in QEMU. Read against `main` at 3020094e
(`kernel/syscall/handlers.c`, `kernel/syscall/ops_wire.c`, `kernel/include/ax/*`).

## 1. Is each syscall registered in the dispatcher on main?
`ax_syscall_register_all` (handlers.c:586-646) registers: read write open close mmap brk getpid clone fork
execve exit wait4 exit_group pipe pipe2 dup3 reboot lseek getdents64 mkdir fcntl uid/gid calls umask
stat lstat newfstatat getcwd chdir vfork writev unlink getppid dup dup2 openat fstat ioctl mprotect munmap
arch_prctl set_tid_address getrandom readlinkat uname rt_sigaction rt_sigprocmask.

| Syscall used by time.c | Registered on main | Needs a backend that is not on main |
|---|---|---|
| clock_gettime, clock_getres, gettimeofday | NO (-ENOSYS) | monotonic clock; ax_time_now is a header only and returns 0 until T024 (RTC, L01) |
| nanosleep, clock_nanosleep | NO | monotonic clock + timed wake (scheduler has ax_sched_block/ax_sched_wake, no timeout wake) |
| poll, select | NO | per-fd readiness from the pipe/VFS backend (L07), wait queues |
| sched_yield | NO (scheduler has ax_sched_yield(), no handler) | none, trivial |
| getrusage | NO | per-process CPU accounting (zeros are a legal stub) |
| getrandom | yes | `OPS->random_fill`: no provider in ops_wire.c ("entropy (unassigned)", T020); NULL gives -ENOSYS |
| pipe2 | yes | `OPS->pipe2` (L07 VFS/pipe), NULL gives -ENOSYS |
| fork, wait4, exit_group, write, read, close | yes | proc ops, only wired when `<ax/proc.h>` exists |

Time sources on main: `ax/time_now.h` (wall clock, header only, returns 0). No `ax/time.h` or
`ax/lapic_timer.h` in `kernel/include/ax` on main, although `arch_init.c` mentions the LAPIC timer
(W11 branch). So there is no monotonic clock API a handler could call yet.

## 2. Which tests could pass with only stub backends
Stub = handler registered, clock stuck at 0 or a constant, nanosleep/poll return at once, rusage zeros,
random_fill writes a fixed pattern, no pipe.

| Tests | With stubs | Needs |
|---|---|---|
| clock_gettime invalid_clock, bad_pointer; clock_getres invalid_clock, bad_pointer; gettimeofday bad_pointer; nanosleep invalid_nsec, bad_pointer; clock_nanosleep invalid_args; poll bad_pointer; select invalid_args (the EINVAL/EFAULT parts) | pass | argument validation + usercopy fixup (EFAULT for pointer 1 needs W12's fault fixup; kernel-half pointers fail the range check alone) |
| clock_gettime layout/both_fields_written/all_basic_clocks, clock_getres sane/null_res, gettimeofday layout/null | pass with a constant clock | handler only |
| clock_gettime monotonic_never_backwards | passes with a constant clock (non-decreasing), proves little | real counter for a meaningful result |
| nanosleep/clock_nanosleep sleeps_at_least, absolute, relative; poll timeout_expires, nfds_zero; select timeout_expires, no_sets | FAIL with an instant stub | a clock that advances plus a timed wake |
| nanosleep_zero, absolute_in_past | pass | handler only |
| sched_yield | pass | trivial handler |
| getrusage (4 tests) | pass with zeros | handler only |
| poll/select on pipes (empty, readable, writable, hup, invalid fd, child wake-up) | FAIL | pipe2 backend + poll/select readiness (L07) + fork/wait4 for the child test |
| getrandom length/zero/nonblock/insecure/large | pass if random_fill fills | provider (T020); a missing provider gives -ENOSYS and all fail |
| getrandom fills_and_varies | FAIL with a fixed-pattern stub (the two draws must differ) | any real changing source |
| getrandom bad_flags | EXPECTED FAIL on main code: handler rejects only unknown bits, so `GRND_RANDOM|GRND_INSECURE` is accepted, Linux returns -EINVAL | one line in `ax_do_getrandom` (L05 owns): decide Linux behaviour or document the deviation |
| 9 skip_* entries | skip | nothing |

## 3. Findings to relay
1. Eight of the eleven syscalls this group needs are not registered at all, so the group would report
   mostly `not ok` in QEMU today. That is a kernel gap, not a test defect.
2. The framework removes each test's `axt_dir` with `rmdir` (84), which is not registered on main, so in
   strict mode every test would fail with "left files in axt_dir". W10's `-DAXT_NO_SCRATCH` mode avoids
   that; no test in this group uses `axt_dir`, so none needs `AXT_NEEDS_SCRATCH()`.
3. getrandom flag combination above (`GRND_RANDOM|GRND_INSECURE`), for L05.
4. `time` (201) is not in the subset. A libc `time()` on Axiovarn has to be built on clock_gettime or
   gettimeofday (both in the subset), so those two are the ones that matter for wall time (T024).
