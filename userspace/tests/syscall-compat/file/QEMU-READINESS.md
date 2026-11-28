<!-- SPDX-License-Identifier: MIT -->
# file/VFS group: QEMU readiness (L10-W12)

Evidence label for everything below: SOURCE-READING of `main` at ff4fbc54 ("Record integration 9: syscall
dispatcher and usermode merged"): `kernel/syscall/handlers.c` (last changed 7014532b, rev 8 handlers from
14fefa26, dispatcher from d7d5c257), `kernel/include/ax/syscall_dispatch.h`, `kernel/syscall/ops_wire.c`,
`kernel/syscall/usercopy.c`, `tests/qemu/syscall-ring3/{main.c,selftest.c,run.sh}`.
Nothing here was run in QEMU. It is a prediction, not a result. The group itself was run on the host only
(HOST-ORACLE, pass=56 fail=0 skip=1, see `file.c`).

## 1. Can the group run on QEMU today? No.
1. No way to start a static ELF in ring 3. `tests/qemu/syscall-ring3` runs hand-written assembly with a
   stubbed ops table; it does not load `file.c`'s binary.
2. `kernel/syscall/ops_wire.c` compiles to nothing until `<ax/proc.h>` exists (absent on main). Main has no
   `kernel/fs`, `kernel/vfs` or `kernel/proc`: L07's VFS adapters are not on main. So `open`, `openat`, `fd_read`,
   `fd_write`, `lseek`, `getdents64`, `mkdir`, `unlink`, `fstat`, `fstatat`, `getcwd`, `chdir`, `fcntl`, `pipe2`,
   `dup`, `dup2`, `dup3`, `fd_close`, `ioctl`, `readlinkat` backends are all NULL.
3. The axt runner itself needs `mkdir` (scratch root and per-test `axt_dir`) and `rmdir` (cleanup) plus
   `getpid`, `write(1)` and `exit_group`. **`rmdir` is not registered on main**, so even with a full VFS every
   test would report "left files in axt_dir (rmdir failed)" and the scratch root would not be removed. This is a
   blocker for L05 (register `rmdir`) or W10 (a no-filesystem runner mode).
4. `_start` reads argc/argv from the initial stack, so the loader (W13) must build one.

## 2. Registered in the dispatcher on main (`REG(...)` in `ax_syscall_init`)
Registered: read, write, open, close, stat, fstat, lstat, lseek, ioctl, writev, pipe, pipe2, dup, dup2, dup3,
fcntl, getcwd, chdir, mkdir, unlink, openat, newfstatat, getdents64.
**NOT registered (return -ENOSYS, "gap to close" per SYSCALL-ABI.md): access, creat, fsync, ftruncate, link,
pread64, pwrite64, readlink, readv, rename, rmdir, symlink.** Only `readlinkat` exists, not `readlink`.

Tests blocked by an unregistered syscall (20 of 57, counting the helpers mk/rm/rd/path_open):
creat_basic_and_trunc (creat); pread_pwrite, pread_pipe_espipe (pread64, pwrite64); readv_writev (readv);
lstat_vs_stat_symlink, newfstatat_variants, symlink_follow_open_and_loop (symlink); access_checks (access);
mkdir_rmdir_basic, mkdir_errors, rmdir_errors, unlink_errors (rmdir); rename_basic_and_replace, rename_errors
(rename, rmdir); link_basic_and_errors (link, rmdir); symlink_readlink (symlink, readlink);
getdents64_lists_entries (rmdir, symlink); ftruncate_shrink_grow, ftruncate_errors (ftruncate, pread64);
fsync_basic_and_errors (fsync).
The other 37 use only registered numbers, but still need a backend (section 3).

## 3. Backend per registered syscall (what the handler needs; NULL op result)
| syscall | op needed | NULL op returns | dispatcher-only checks (no backend) |
|---|---|---|---|
| open, openat | open / openat | -ENOSYS | "" -> ENOENT, bad path ptr -> EFAULT (after the op-NULL check) |
| close | fd_close | -EBADF | none |
| read, write, writev | console (fd 0,1,2 while fds_bound=0) or fd_read/fd_write | -EBADF (ENOSYS if fds_bound) | user range -> EFAULT, writev count > 1024 -> EINVAL |
| lseek | lseek | -ENOSYS | fd > INT_MAX -> EBADF, whence > 4 -> EINVAL |
| dup, dup2 | dup, dup2 | -EBADF | none |
| dup3 | dup3 or dup2 | -ENOSYS | bad flags -> EINVAL, old == new -> EINVAL (checked first, no backend) |
| pipe, pipe2 | pipe2 | -ENOSYS | bad flags -> EINVAL, user range -> EFAULT (after the op check) |
| fcntl | fcntl | -ENOSYS | fd > INT_MAX -> EBADF, unknown cmd -> EINVAL, DUPFD arg > INT_MAX -> EINVAL |
| ioctl | console for fd 0..2 (TCGETS, TIOCGWINSZ answered by the dispatcher), else ioctl | -ENOTTY (-EINVAL for console fds) | none |
| stat, lstat, newfstatat | fstatat | -ENOSYS | bad flags -> EINVAL, stat buf range -> EFAULT, "" -> ENOENT |
| fstat | fstat | -ENOSYS | stat buf range -> EFAULT |
| getcwd, chdir | getcwd, chdir | -ENOSYS | getcwd size 0 -> ERANGE (after the op check) |
| mkdir, unlink | mkdir, unlink | -ENOSYS | "" -> ENOENT, bad path -> EFAULT |
| getdents64 | getdents64 | -ENOSYS | fd > INT_MAX -> EBADF, user range -> EFAULT |

## 4. What `tests/qemu/syscall-ring3` gives
Hand-written ring 3 asm, one binary, 7+ numbered checks (getpid, write, bad fd -> EBADF, kernel pointer and
wrapping range -> EFAULT, unassigned number -> ENOSYS, 64-bit nr that narrows to getpid -> ENOSYS), verdict via
`reboot` and isa-debug-exit. Backend is a stub: `getpid` returns 1, `write` goes to the serial console, `exit`
ends QEMU. All other ops are NULL. `arch_copy_*` is a plain UNCHECKED copy (scaffolding, per the comments in
selftest.c), so a user pointer that passes the range check but is unmapped would fault, not return -EFAULT.
Of my file syscalls it exercises only `write` on fd 1, EBADF on fd 7 and the EFAULT range checks.

## 5. Which tests pass with only stub ops (the ring3 selftest table)
- Under the axt runner as it is: **none**. The runner's first `mkdir` returns -ENOSYS, so the group prints
  `not ok 0 scratch-root` and exits 1.
- If the runner were bypassed (hand-written asm or a no-fs runner mode), whole tests that pass with the NULL
  ops table: `close_badfd` (fd_close NULL gives EBADF for both asserts, same as a real fd table).
- Single assertions that the dispatcher decides without a backend (candidates for a no-fs first target, each
  needs the op to be non-NULL where marked): `dup3(a, a, 0)` -> EINVAL and `dup3(a, b, bad flag)` -> EINVAL
  (no op needed); `dup(-1)`, `dup2(-1, x)` -> EBADF (NULL op, passes by accident); `write(1, ...)` ok via the
  console op; `write(1, kernel pointer)` and wrapping range -> EFAULT (already in ring3 selftest);
  `ioctl(0, TCGETS)` and `ioctl(0, TIOCGWINSZ)` succeed on the console (dispatcher answers) so
  `ioctl_tty_efault_if_tty` would stop skipping, but its BADPTR (address 1) passes the range check and then needs
  a fault-safe copy (`ax/fixup.h`, L04 #PF hookup), which the selftest's unchecked copy does not provide.
  The remaining single-assertion cases (ENOENT on "", EFAULT on path, fcntl EINVAL, lseek EINVAL, getcwd ERANGE,
  stat EINVAL flags, pipe EINVAL flags) are decided by the dispatcher but only after a non-NULL op check, so they
  need a stub op that exists.

## 6. First realistic QEMU target
Needs, in order: (1) `rmdir` registered (or a no-fs runner mode); (2) an ELF/initrd path to start a static
binary (W13/L06); (3) a tmpfs-like VFS backend (open/openat, fd_read/fd_write, fd_close, lseek, fstat, fstatat,
mkdir, unlink, getdents64) wired into `ax_syscall_ops_t`; (4) fcntl/dup/dup2/dup3/pipe2/getcwd/chdir backends
from W11's fd table. With (1)-(3) only, the 37 tests that use registered numbers would still fail wherever they
need dup, pipe, fcntl or cwd (not counted). Expect these to be genuine findings, not test bugs.

## 7. Mismatches found by reading (L05 to decide; not edited by me)
- **writev deviation vs handler**: docs/SYSCALL-ABI.md says total over INT64_MAX returns -EFAULT, but
  `ax_do_writev` returns -EINVAL (with no bytes written yet) when a single iovec length is > INT64_MAX, and a
  later-iovec overflow returns the partial total, never an error. A length <= INT64_MAX that is not a valid user
  range gives -EFAULT through the range check, which is what `writev_total_overflow_DEVIATION` currently hits
  (len 0x7fff...ffff). So the test passes on the range check, not on the documented overflow rule, and a
  len >= 2^63 test would expect -EINVAL per the handler but -EFAULT per the doc.
- **ioctl(-1, TCGETS)**: with no `ioctl` op the handler returns -ENOTTY, not -EBADF. `ioctl_badfd` expects EBADF
  (Linux). It fails against main's dispatcher with a NULL ioctl op; a real op may fix it. Marked for triage.
- **BADPTR = address 1** is inside the user range, so my EFAULT cases test the fault-fixup path, not only the range
  check. If that is wanted only later, add kernel-address variants (0xFFFF800000000000) that the range check rejects.

## 8. AXT_NO_SCRATCH: which tests need the scratch directory (SOURCE-READING of file.c)
W10's `AXT_NO_SCRATCH` runner mode skips the per-test `axt_dir` (no mkdir/rmdir by the runner). Tests that
touch the filesystem start with `AXT_NEEDS_SCRATCH();` in `file.c` (skipped with "needs scratch fs" under `-DAXT_NO_SCRATCH`): 47 of 57. They use `axt_dir`, `axt_path` or the
helpers mk/rm/rd/path_open, so they cannot run in that mode.

Ten tests use no scratch path and could run under `AXT_NO_SCRATCH` (they still need the listed ops):
| test | syscalls | needs on main | blocked by an unregistered syscall |
|---|---|---|---|
| close_badfd | close | none (NULL fd_close gives EBADF) | no |
| open_efault | open | open op non-NULL (bad pointer 0 and 1) | no |
| ioctl_badfd | ioctl | none, but expects EBADF and main gives ENOTTY (see section 7) | no |
| ioctl_tty_efault_if_tty | ioctl | console op; BADPTR needs a fault-safe copy | no |
| pipe_roundtrip_and_eof | pipe, read, write, close | pipe2, fd_read/fd_write, fd_close | no |
| pipe_wrong_direction_ebadf | pipe, read, write, close | same | no |
| pipe_efault | pipe, pipe2 | pipe2 op, fault-safe copy | no |
| pipe2_flags | pipe2, fcntl, read, close | pipe2, fcntl, fd_read, fd_close | no |
| lseek_pipe_espipe | pipe, lseek, close | pipe2, lseek | no |
| pread_pipe_espipe | pipe, pread64, pwrite64 | pipe2 | yes: pread64, pwrite64 |
So with `AXT_NO_SCRATCH`, a pipe-only target needs just a pipe/fd backend and no filesystem. The other 47 need a
real VFS plus `mkdir`, `unlink` and (for most) `rmdir` registered.
Evidence: HOST-ORACLE for the host run of the group (pass=56 fail=0 skip=1 via framework/run-host.sh at merge 1f3189a9 plus this
change); the table above is SOURCE-READING, not run on QEMU.
