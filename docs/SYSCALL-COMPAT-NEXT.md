<!-- SPDX-License-Identifier: MIT -->
# Syscall compatibility: second wave of tests (proposal)

Author: L10-W15 for L10 (T014). Status: PROPOSAL. No test is written by this document.
Evidence label for everything below: **HOST-TOOL** (static scans and reading source on the host; nothing was run in QEMU, and no kernel code was executed).

## Inputs and method

- Uncovered list: `coverage.py --results` over the clean tips, against main cc7178f8's `syscall.h` (109 entries), 29 syscalls (`docs/SYSCALL-COMPAT-COVERAGE.md`; rt_sigsuspend, umask and setrlimit became covered in wave 1).
- W09's `scan-toybox.py` on the pinned toybox 0.8.12 tarball (sha256 `ad88a921...fd2e`, provenance trust-on-first-use), rerun with an empty subset header so that it reports per-syscall command lists for in-subset calls too (HOST-TOOL, reachability from source, not a trace). Counts are the number of default-y toybox commands that call the libc function directly ("T1"); "pend" is toybox `toys/pending`; "lib" means a shared `lib/` helper can reach it.
- W08's inventory priorities (`inventory.py`, P0 needed by musl static startup or fork/exec/wait of a shell, P1 basic shell and common toybox commands, P2 common with a fallback, P3 rare). W08 curated those by hand from musl 1.2.6.
- musl 1.2.6 source (`~/.cache/axiovarn/L05-W04/musl-1.2.6`), checked with `rg` for which syscall number each libc function issues on x86-64.
- Handler status: `git grep 'REG(AX_SYS_'` on main cc7178f8 (60 handlers). A test for a syscall without a handler can only report MISSING in QEMU; it is still worth writing because it records the gap.
- L05's ranking (POLICY section 6): the first image ships toybox `ls`, `cat`, `echo`, `mkdir` plus `axps`; the first group after the T025 chain is what blocks `dash -i` and `abort()`.

Observation that shapes the ranking: on x86-64 musl uses the legacy numbers for `access`, `mkdir`, `unlink`, `rmdir`, `rename`, `readlink`, `chmod` (`SYS_access`, `SYS_mkdir`, ...), so the `*at` calls below are reached only by toybox's own code, `fts`, `posix_spawn` and callers that use them explicitly. `faccessat` with `AT_EACCESS` goes through `faccessat2`, or on kernels without it through a `setreuid`/`setregid` dance (`src/unistd/faccessat.c:18-21`), which is why the uid-changing calls are not only about `su`.

## Ranked list

Rank = order in which to write tests. "Tests" is a rough size (success case plus the main error cases). Host-oracle remarks say what is safe to run on the host (see "Safety" below).

| # | Syscall | Why (evidence) | Pri (W08) | Handler on main | Owner | Tests | Notes for the author |
|---|---|---|---|---|---|---|---|
| 1 | `set_tid_address` (218) | musl startup: `__init_tls.c`, `_Fork.c`, `pthread_create.c` | P0 | yes | W13 | 2 | Returns the caller's tid (equals `getpid` in a single-threaded process; equals the child's own pid after fork). Linux does not validate the pointer; assert the return value only. |
| 2 | `arch_prctl` (158) | musl startup sets the thread pointer (`ARCH_SET_FS`); `src/linux/arch_prctl.c` | P0 | yes | W13 | 4 | `ARCH_SET_FS`/`ARCH_GET_FS` round trip (restore the old value), unknown code EINVAL, `ARCH_GET_FS` with a bad pointer EFAULT, non-canonical `ARCH_SET_FS` address EPERM on Linux. The freestanding runner uses no TLS, so setting FS is safe if restored. |
| 3 | `tkill` / `tgkill` (200, 234) | musl `raise`, `abort`, `pthread_kill` (L10 scan); handlers exist on main (`tgkill_not_in_subset` placeholder in process.c is stale) | P1 | yes | W11 | 4 | Signal 0 probes existence; SIGUSR1 to self via `tgkill` with the right tgid/tid delivers; wrong tgid ESRCH; bad signal EINVAL; tid <= 0 EINVAL. Only SIGUSR1/SIGTERM (no core signals). Replace the placeholder. |
| 4 | `futex` (202) | musl locks, `call_once`, pthread (`__wait.c`, `__timedwait.c`); T0 | P1 | no | W13 | 6 | `FUTEX_WAIT` with a changed value EAGAIN; with a 50 ms relative timeout ETIMEDOUT; `FUTEX_WAKE` with no waiter returns 0; a real wake across `fork` on a `MAP_SHARED|MAP_ANONYMOUS` word (non-private ops); unknown op ENOSYS; bad address EFAULT. Needs `AX_FUTEX_*` constants (axt_linux.h or L05). |
| 5 | `chmod` (90) | W08 P1 `chmod(1)`; musl `chmod()` issues this number; not reached directly by default toybox commands | P1 | no | W12 | 4 | Mode change visible in `stat`; ENOENT, ENOTDIR, EFAULT, ENAMETOOLONG; symlink is followed. |
| 6 | `faccessat` (269) | T1 15 commands (`cp`, `find`, `hexedit`, `login`, `losetup`, ...), pend 5, lib yes; musl `faccessat` | P2 | no | W12 | 5 | `AT_FDCWD` and a real dirfd, relative and absolute path, EBADF, ENOTDIR for a file dirfd, EINVAL for bad mode. The 4th argument (flags) is ignored by the raw call; see `faccessat2` below. |
| 7 | `unlinkat` (263) | T1 12 commands (`find`, `cp`, `ln`, `gzip`, `bzcat`, ...), pend 10, lib yes; musl `rmdir`/`unlink` fallbacks | P2 | no | W12 | 5 | File, `AT_REMOVEDIR` on a directory, EISDIR for a dir without the flag, ENOTDIR for a file with the flag, ENOENT, EBADF, EINVAL for unknown flags, dirfd-relative. |
| 8 | `fchmodat` (268) | T1 5 commands (`cp`, `gzip`, `makedevs`, `shred`, `tar`), pend 2 | P2 | no | W12 | 4 | dirfd-relative, EBADF, ENOENT; the raw call has only 3 arguments (musl emulates `AT_SYMLINK_NOFOLLOW` itself), so do not test the flag. |
| 9 | `fchmod` (91) | T1 3 (`cp`, `cpio`, `login`), pend 1, lib yes | P2 | no | W12 | 3 | By fd, EBADF; mode visible in `fstat`. |
| 10 | `mkdirat` (258) | T1 3 (`cp`, `cpio`, `tar`), pend 2, lib yes | P2 | no | W12 | 4 | dirfd-relative, EEXIST, ENOENT, ENOTDIR, EBADF; the umask applies. |
| 11 | `readlinkat` (267) | T1 2 (`login`, `tty`), pend 1, lib yes; handler exists | P2 | yes | W12 | 4 | Does not NUL-terminate, truncates silently, EINVAL for a non-link or `bufsiz` 0, dirfd-relative, EBADF. Mirror the existing `readlink` tests. |
| 12 | `renameat` (264) | T1 2 (`cp`, `ln`), pend 4, lib yes | P3 | no | W12 | 3 | Two dirfds, replace an existing file, EXDEV is not testable on one fs; EISDIR/ENOTDIR as in the `rename` tests. |
| 13 | `fchdir` (81) | `find` (T1 1), `posix_spawn` file actions (`src/process/posix_spawn.c`), lib yes | P2 | no | W12 | 3 | Change into an opened directory and check `getcwd`, ENOTDIR for a file fd, EBADF. Restore the old cwd (process-wide state). |
| 14 | `getgroups` (115) | `id` (T1 1), `src/unistd/getgroups.c` | P2 | no | W11 | 3 | `size 0` returns the count and writes nothing; `size` smaller than the count EINVAL; bad pointer EFAULT. Do not hard-code group ids; compare with the first call. |
| 15 | `setuid` / `setgid` (105, 106) | `su`, `login`, `posix_spawn` (`POSIX_SPAWN_RESETIDS`); pend 1 each, lib yes | P2 | yes | W11 | 3 each | Host, unprivileged: setting the current id succeeds, another id EPERM. Privileged behaviour (drop to a different id, then regain fails) only in a forked child and preferably in QEMU; never as root on the host without the guard in "Safety". |
| 16 | `reboot` (169) | `reboot`/`oneit` (T1 2), init ends QEMU runs; handler exists | P1 | yes | W11 | 4 | **Never issue a valid-magic call on the host** (as root it halts or reboots the machine). Per `docs/SYSCALL-ABI.md` the order is capability first, then magic/cmd; main has no credentials yet, so there is no EPERM path and wrong magic or cmd gives EINVAL. Test the EINVAL cases (bad magic1, bad magic2, unknown cmd, CAD_ON/OFF) as SPEC cases for QEMU; on an unprivileged host every call gives EPERM (Linux order), so the host run can only assert EPERM. Add the EPERM case when L07's cred layer lands. W08's ring-3 selftest issues `reboot` but is not a group test. |
| 17 | `times` (100) | dash `times` builtin; `src/time/times.c`; none of the default toybox commands call it | P3 | no | W14 | 3 | Return value is a non-decreasing tick count; child times appear in `tms_cutime` after waiting for a busy child (use a bounded loop); bad pointer EFAULT (and `times(NULL)` is valid on Linux). |
| 18 | `sigaltstack` (131) | `src/signal/sigaltstack.c`; used by runtimes for stack-overflow handlers; never reached by T1 | P3 | no | W11 | 4 | Query returns `SS_DISABLE`; install a stack, query returns it; stack smaller than `MINSIGSTKSZ` ENOMEM; handler run with `SA_ONSTACK` sees its stack pointer inside the alt stack (use SIGUSR1, never SIGSEGV). |
| 19 | `flock` (73) | `flock(1)` only (T1 1) | P3 | no | W12 | 3 | `LOCK_EX` on two opens of the same file in one process conflicts: second `LOCK_EX\|LOCK_NB` returns EAGAIN; `LOCK_UN` releases; EBADF; EINVAL for a bad op. |
| 20 | `chown` / `fchown` / `lchown` (92, 93, 94) | `cp -p`, `cpio`, `login`, `tar` (fchown T1 3, pend 1; chown/lchown reached only via musl) | P2/P3 | no | W12 | 3 each | Unprivileged host runs only: changing to the current uid/gid or `-1,-1` succeeds, to another uid EPERM, ENOENT, EBADF (`fchown`), `lchown` does not follow a symlink. Root semantics in QEMU. |
| 21 | `setgroups` (116) | `login`; lib yes; privileged only | P3 | no | W11 | 2 | Unprivileged: EPERM; size over 65536 EINVAL; bad pointer EFAULT (check order against Linux: permission first). Root cases QEMU only. |
| 22 | `setreuid` / `setregid` (113, 114) | musl `faccessat` fallback only; no T1 command | P3 | no | W11 | 2 each | Unprivileged: `(-1,-1)` is a no-op returning 0, setting to the current ids succeeds, another id EPERM. |
| 23 | `set_robust_list` (273) | `pthread_create`, `pthread_mutex_trylock` (musl ignores failure) | P3 | no | W13 | 2 | `len` not 24 EINVAL, 24 succeeds; tolerate ENOSYS in a kernel that omits it only through the documented ENOSYS test class, not silently. |
| 24 | `getdents` (78) | permanently ENOSYS by policy (`docs/SYSCALL-ABI.md`); musl uses `getdents64` | P3 | no (by design) | W12 | 1 | One test asserting `-AX_ENOSYS` for 78 (not a Linux oracle: record as SPEC, no host evidence; use `AXT-EVIDENCE: NONE` so coverage lists it as no oracle, or skip this row) |

Totals: 24 rows, about 80 test cases; rows 1-11 are roughly 45 of them. Row numbers below refer to the table.

### Owner balance
- **W13** (memory): rows 1, 2, 4, 23 (startup, threading primitives), about 14 cases.
- **W11** (process/signals/identity): rows 3, 14, 15, 16, 18, 21, 22, about 25 cases. If W11 is saturated, move row 16 to W13.
- **W12** (file/VFS): rows 5-13, 19, 20, 24, about 40 cases; the toybox-driven and largest group, so split rows 5-9 to W12 and rows 10-13, 19, 20 to W14 if W14 has capacity.
- **W14** (time/poll/socket): row 17 (`times`), plus the file rows above if W12 is saturated. W02 owns the socket matrix (T033) under `socket/`; none of this list is socket work.

### Wave boundaries
- **Wave 2a** (blocks startup, `dash -i`, `abort()`, the first image): rows 1-4, 16 (EINVAL cases), plus `chmod`/`faccessat`/`unlinkat`/`mkdirat` (5-7, 10) because the shipped `mkdir` and any `rm` reach them.
- **Wave 2b** (common toybox commands, `cp`/`ln`/`tar`/`find`/`id`/`login`): rows 8, 9, 11-15, 20.
- **Wave 2c** (rare): rows 17-19, 21-24.

## Safety rules for the authors (host runs)
1. Tests that change process-wide state (`umask`, cwd via `fchdir`, rlimits, signal mask, alt stack, FS base) must restore it before returning or run in a child created with `axt_spawn`.
2. No test may issue `reboot` with valid magic numbers on the host. A test that needs one must skip on the host; the framework has no guest-only macro yet, so ask W10 for one (or keep such cases out of host-built groups).
3. Identity changes (`setuid` and family, `chown` to other ids) are valid on the host only when unprivileged; when `geteuid() == 0` they must run in a forked child or be skipped, so the runner cannot lose privileges or alter files outside its scratch dir.
4. No test may deliver SIGSEGV, SIGABRT or other core-dumping signals (`sigaltstack` handler tests use SIGUSR1).
5. Every child loop is bounded and every wait has a pipe handshake or timeout (see review findings W11-1, W11-2).
6. Syscalls with no handler on main (most rows; handler column) will report MISSING/ENOSYS in QEMU: keep those tests, they are the gap list.

## Related gaps, not in the 29
- `faccessat2` (439) and `fchmodat2` (452): musl tries `faccessat2` first and only then falls back (`faccessat.c:29-37`); not in the subset until L05 adds them.
- The ABI constants the new tests need are now in `abi_types.h` (checked: `AX_FUTEX_WAIT/WAKE/PRIVATE_FLAG`, `AX_ARCH_SET/GET_FS/GS`, `AX_LOCK_*`, `AX_SS_DISABLE`, `AX_MINSIGSTKSZ`, `AX_RLIMIT_*`, `AX_AT_REMOVEDIR`). Authors should use those names, not `axt_linux.h` copies.
- `getdents` (78) is permanently `-AX_ENOSYS` by policy (`docs/SYSCALL-ABI.md`): row 24 only pins that behaviour; it carries no Linux oracle.
- `reboot` is capability-first (Linux order) but main has no credentials yet, so there is no EPERM path (row 16).

## How to regenerate the data
`scan-toybox.py TOYBOX_SRC HDR` with a header whose `AX_LINUX_SYSCALLS` has no real entries prints per-syscall command lists for every reached syscall. Handler status: `git grep 'REG(AX_SYS_' <commit> -- kernel`. Coverage: `coverage.py --results FILE`.
