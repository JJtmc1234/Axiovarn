<!-- SPDX-License-Identifier: MIT -->
# Kernel-side syscall interface

Implementation: `kernel/syscall/{dispatch,usercopy,handlers}.c`. Backends are injected via `ax_syscall_ops_t` (console, proc, mm, vfs, arch copy primitive); a NULL op gives ENOSYS. Handlers are `ax_do_<name>`.
Status: HOST-TESTED (`tests/host/syscall/run.sh`, 108 cases, ASan+UBSan). NOT QEMU-TESTED: no arch entry stub, fixup-capable copy primitive or console backend exists yet. fork/clone/execve/wait4/open/close/brk/mmap are thin validated wrappers over ops, with no backend behind them yet.

Author: L05-W10 (T010 plan). Header: `kernel/include/ax/syscall_dispatch.h`.
Numbers and errnos: `kernel/include/ax/syscall.h` and `docs/SYSCALL-ABI.md` (W01). This doc defines no numbers.
Status: SPEC. No kernel code exists to test it against (T008 unclaimed). Only the header compile is HOST-TESTED.

## 1. Flow
user `SYSCALL` -> arch entry stub (saves regs, builds `ax_syscall_frame_t`) -> `ax_syscall_dispatch(frame)` -> table lookup -> `ax_do_<name>(frame)` -> `ax_sysret_t` -> stub stores it in user rax -> `SYSRET`.

Register convention (Linux x86-64, per T010 scope): nr in rax; args rdi, rsi, rdx, r10, r8, r9; result in rax; rcx/r11 clobbered. All other registers preserved. Arch-specific code is limited to the stub (T006/T013 owners); dispatcher and handlers are arch-neutral.

## 2. Signatures
- `typedef int64_t ax_sysret_t;` success is >= 0, failure is `-AX_Exxx`. `AX_IS_ERR(r)` is true for [-`AX_MAX_ERRNO`, -1] (4095), same as Linux, so large mmap addresses are not mistaken for errors.
- `typedef ax_sysret_t (*ax_syscall_fn)(const ax_syscall_frame_t *f);` handlers read raw `f->arg[0..5]` and cast. Handlers never assume an argument is valid.
- `ax_sysret_t ax_syscall_dispatch(ax_syscall_frame_t *f);`

## 3. Handler table
`ax_syscall_entry_t { fn, name, nargs, flags }`. Two tables following W01's number space: Linux-compatible (index = nr, 0..511, `AX_SYSCALL_LINUX_TABLE_SIZE`) and native (index = nr - `AX_SYS_NATIVE_FIRST`, 4096..8191, `AX_SYSCALL_NATIVE_TABLE_SIZE`). 512..4095 and everything above 8191 are reserved and always ENOSYS. Build the Linux table from `AX_LINUX_SYSCALLS(X)` where practical. Static initialisation is preferred (designated initialisers on `AX_SYS_*`); `ax_syscall_register(nr, entry)` exists for modules at early init and returns 0, `-AX_EINVAL` (nr outside both ranges, or NULL entry/fn) or `-AX_EEXIST` (slot already taken; the old handler is kept). After init the table is read-only (no locking on lookup). `ax_syscall_lookup()` returns NULL for holes.

## 4. ENOSYS fallback (normative)
Any nr outside both tables (including 512..4095), or a hole (`fn == NULL`), returns `-AX_ENOSYS`. Never panic, never signal/kill the task, never return a different errno. Holes inside the Linux range (0..511) and the native range fire the `unknown_syscall` ops hook once per nr (wire it to `ax/log.h`); reserved/out-of-range numbers return ENOSYS silently (no per-nr slot). The range test is done on the full 64-bit nr before any narrowing, with nr and pid, so the syscall inventory (W09) can find gaps. Handlers for unsupported flags/options of an implemented call return `-AX_EINVAL` (unknown flag bits) or `-AX_ENOSYS` (whole feature absent, e.g. `clone` with `CLONE_NEWNS`); document which in the handler.

## 5. User-pointer validation (normative)
1. A user pointer is only dereferenced through `ax_copy_from_user`, `ax_copy_to_user`, `ax_strncpy_from_user`. Never cast and read directly (SMAP/PAN on where available).
2. Range check first: `ax_user_range_ok(ptr, len)` (below `AX_USER_TOP`, no wraparound). Failure -> `-AX_EFAULT`, nothing copied.
3. Valid range but unmapped/unreadable page: the copy helpers must survive the page fault via a fixup table and return `-AX_EFAULT`. A kernel-mode fault with no fixup entry stays a kernel bug (panic). This needs the page-fault handler (T006) to cooperate: **dependency, not yet existing**.
4. Lengths from user (read/write `count`, argv sizes) are clamped before allocation. Never `kmalloc(user_len)` unbounded; transfer in chunks (suggest 4 KiB bounce buffer) or map-and-copy.
5. Strings: max length `AX_PATH_MAX` (4096 incl. NUL) for paths; over-long -> `-AX_ENAMETOOLONG`, never silent truncation. argv/envp: bounded count and total size (suggest 128 KiB total + 32 pages worth, ARG_MAX style) -> `-AX_E2BIG` when exceeded.
6. TOCTOU: copy user data into kernel memory once, then validate the kernel copy. Do not re-read user memory after checking it.
7. Partial success: `read`/`write` report bytes transferred if >0 before a fault; fault on the first byte -> `-AX_EFAULT`.
8. Copy helpers may sleep (fault in pages); do not call while holding spinlocks.

## 6. First handler set
Target: static musl binaries, dash-class shell, init. Semantics are Linux-compatible unless noted. "MVP" is the minimum for 0.0.3 userspace; "later" can return ENOSYS or EINVAL.

| nr (AX_SYS_) | args | MVP behaviour | Notes / errno |
|---|---|---|---|
| read | fd, buf, n | read from fd table entry; console tty first | EBADF, EFAULT, EINTR later |
| write | fd, buf, n | write to fd; fd 1/2 reach console | EBADF, EFAULT; stdout may be a short write, callers loop |
| open | path, flags, mode | resolve via VFS; O_RDONLY/WRONLY/RDWR, O_CREAT, O_TRUNC, O_APPEND, O_CLOEXEC, O_DIRECTORY | ENOENT, EACCES, EMFILE, ENAMETOOLONG. musl may call openat: provide it by the same handler (`dirfd` AT_FDCWD only at first) |
| close | fd | release fd | EBADF |
| brk | addr | grow/shrink heap; addr 0 returns current break | on failure returns the unchanged break (Linux ABI), not an errno |
| mmap | addr, len, prot, flags, fd, off | MAP_PRIVATE\|MAP_ANONYMOUS only first; file maps later | EINVAL, ENOMEM; len rounded up to pages; hint addr optional; MAP_FIXED later |
| execve | path, argv, envp | load static ET_EXEC (W13 contract), replace image, build stack with argc/argv/envp/auxv | ENOENT, ENOEXEC, E2BIG, EFAULT; on success no return to old image; fds without CLOEXEC kept |
| fork | none | copy-on-write copy of address space and fd table; child gets 0 | ENOMEM, EAGAIN |
| clone | flags, stack, ptid, ctid, tls | MVP: only the fork/vfork subset (flags = SIGCHLD, optionally CLONE_VFORK\|CLONE_VM); no threads yet | other flags -> EINVAL. Threads arrive with T008 scheduler |
| wait4 | pid, wstatus, opts, rusage | wait for child (pid -1 and specific), write status via `ax_copy_to_user`; WNOHANG | ECHILD, EFAULT; rusage may be ignored if NULL, zero-filled otherwise |
| exit / exit_group | status | terminate task/process; reparent children to init; notify parent. NORETURN flag | exit_group == exit while single-threaded |

Also strongly likely needed by musl startup even for hello world (W09's inventory is authoritative; list here is a hint, not a requirement): `arch_prctl` (TLS, fs base), `set_tid_address`, `ioctl` (TIOCGWINSZ, termios), `writev`, `getpid`, `rt_sigaction`/`rt_sigprocmask` (may stub to 0), `uname`, `getcwd`, `fstat`, `lseek`, `munmap`, `dup2`, `pipe`. Anything not implemented follows section 4.

## 7. Process model hooks needed from T008
Per-task: fd table, address space handle, brk, cwd, parent/child links, exit status. These are owned by T008; the handlers above call into them through whatever interfaces T008 defines. This spec does not fix them.

## 8. Testing contract
Each handler lands with an `AXV-TEST` suite (docs/DECISIONS.md format), at minimum: success path, bad pointer (EFAULT with a kernel-chosen unmapped user address), ENOSYS for an unassigned number, wraparound pointer (`ptr = AX_USER_TOP - 1, len = 2`). Report as QEMU-TESTED only with the serial log.

## 9. Open items
- Resolved with W01 (syscall.h, branch agent/L05-W01 commit 95d308b): numbers, `AX_SYS_NATIVE_FIRST/LAST`, `AX_MAX_ERRNO`, all errnos used here (ENAMETOOLONG, E2BIG, ECHILD, EMFILE, EACCES, EAGAIN, EINTR, ENOEXEC exist).
- `AX_PATH_MAX` now comes from W01 (2b76066). Register on an occupied slot returns -AX_EEXIST.
- Whether `ax_syscall_dispatch` runs with interrupts enabled, and preemption points, depend on T006/T008.
- Page-fault fixup mechanism (section 5.3) is a T006 dependency.
- Not yet verified: W01's header is on another branch; compile check below uses it via `git show`, not a merged tree.

## 10. Backend contract: ops each owner must implement (rev 2)
All in `ax_syscall_ops_t` (`kernel/include/ax/syscall_dispatch.h`), installed once via `ax_syscall_init(&ops)`. A NULL op means ENOSYS (EBADF for close/dup/dup2). Pointers named `k*` are kernel pointers; `u*` are user values the backend must only touch through `ax_copy_*`. Ops run in the context of the calling process; "current" is the backend's notion.

| Owner | Ops | Notes |
|---|---|---|
| W12 (entry/arch) | `arch_copy_from_user`, `arch_copy_to_user` | MUST survive page faults via a fixup table and return -AX_EFAULT; range already checked. `set_fs_base`, `get_fs_base`: write/read FS base and save it per thread across context switch (musl TLS). Plus the SYSCALL stub that builds `ax_syscall_frame_t`, calls `ax_syscall_dispatch`, stores rax. |
| W11 (proc) | `getpid`, `getppid`, `exit(status, whole)`, `fork(frame)`, `clone(frame)`, `wait4(pid, *kstatus, options)`, `execve(kpath, uargv, uenvp, frame)`, `fd_close`, `dup`, `dup2`, `set_tid_address(uptr)` | exit does not return. wait4 must sleep and retry internally on AX_PROC_BLOCK; dispatcher copies *kstatus and zero-fills rusage. fork/clone: child's return value 0 is set by the backend (frame copy). execve calls W13's loader and fd_closeexec. |
| L04 (mm) | `brk(addr)`, `mmap(addr,len,prot,flags,fd,off)`, `munmap`, `mprotect` | brk returns the current break on failure (Linux). mmap: addr/len pre-checked for user range, len != 0; page alignment of munmap/mprotect addr checked by the dispatcher. |
| L06/L07 (console, vfs) | `console_write(kbuf,n)`, `console_read(kbuf,n)`, `console_winsize(&rows,&cols)` optional, `open(kpath,flags,mode)`, `unlink(kpath)`, `openat(dirfd,kpath,flags,mode)`, `fstat(fd,kstat,144)`, `ioctl(fd,cmd,uarg)` for non-console cmds, `readlinkat(dirfd,kpath,kbuf,n)` | fd 0/1/2 map to the console in the dispatcher until the fd table backs them (write/read check fd directly today; this should move to the fd table once W11 and L07 agree). fstat must fill the Linux x86-64 `struct stat` layout (144 bytes). |
| Entropy owner (L16, T020) | `random_fill(kbuf,n,flags)` = `ax_rng_getrandom` | getrandom returns ENOSYS until someone provides it. Do NOT fake it with a constant in a real build. |
| Anyone | `unknown_syscall(nr)` | wire to ax/log.h |

Handled entirely in the dispatcher (no op needed): `uname` (sysname "Axiovarn", release/version from `AX_UNAME_RELEASE`/`AX_UNAME_VERSION`, nodename fixed "axiovarn" until a hostname store exists; programs that test for "Linux" will notice), `ioctl` TCGETS (fixed cooked-mode termios) and TIOCGWINSZ (backend size or 25x80 default) on fd 0..2 when a console backend exists, `arch_prctl` argument checks.

### writev and the musl first set
W07's musl-linked inventory (e57df59) is the real first set: arch_prctl brk close execve exit_group ioctl mmap munmap open read set_tid_address unlink write writev. All have handlers. `writev` (nr 20): at most 1024 iovecs (else -EINVAL); the iovec array range is checked up front; each 16-byte iovec is copied in once, individually; zero-length entries are skipped without looking at their base; total length is overflow-checked against INT64_MAX; an error after some bytes were written returns the byte count (the next call then reports the fault, as Linux does); a short write ends the call. `ioctl` on a non-console fd returns -ENOTTY (musl's isatty probe).

### Stubs, stated honestly
- `rt_sigaction`, `rt_sigprocmask`: validate arguments and return success; zero the "old" values. **No signal is ever delivered or blocked.** Replace when a signal subsystem exists.
- `wait4` rusage is zero-filled (no accounting).
- `ioctl` TCSETS and friends are not handled (EINVAL on console, ENOTTY elsewhere), so raw-mode programs will not work yet.
- `arch_prctl` supports only ARCH_SET_FS/ARCH_GET_FS.

## 11. QEMU selftest (ring 3 through the real dispatcher)
`tests/qemu/syscall-ring3/run.sh [outdir]` builds from commits only: W12 `agent/L05-W12-clean` 2b87739cd4 (kernel base, usermode, fixup, frame-saving stub) + L04 `agent/L04-int` 565b8c77ae (GDT) + this repo's `kernel/syscall/*.c` + `tests/qemu/syscall-ring3/{main,selftest}.c`), makes an ISO under ~/.cache/axiovarn/<agent id>/ (never /tmp; deleted after the run), boots it in QEMU/KVM with OVMF and prints the serial log. A ring 3 program calls: getpid (expects 1), write (expects length), write to fd 7 (-EBADF), write from a kernel pointer (-EFAULT), write with a wrapping range (-EFAULT), unassigned nr 999 and `0x100000027` (both -ENOSYS, the latter must not alias getpid), then `writev` over three iovecs (message, a zero-length entry with a garbage base, a second message; expects the sum of the two lengths and both messages on the console), `writev` with 1025 iovecs (-EINVAL), isatty probe `ioctl(1, TCGETS)` (0, ICANON set) and `ioctl(5, TCGETS)` (-ENOTTY), then exit(0). Registers r8/r9 are checked to survive. Exit status N names the failed check (9 writev total, 10 writev cnt, 11 TCGETS on console, 12 TCGETS on non-tty). Negative controls (QEMU rc=35): expecting -26 instead of -ENOTTY gave status=12; expecting one extra byte from writev gave status=9.

Result (QEMU-TESTED, KVM, 2026-11-28, rerun from commits with the pinned refs above):
```
Axiovarn kernel booted
AXV-TEST BEGIN syscall-ring3
hello from ring 3 via real dispatcher
AXV-TEST PASS syscall.ring3_dispatch (exit status=0; nonzero = number of the failed check)
AXV-TEST END syscall-ring3 pass=1 fail=0 skip=0
```
QEMU exit 33 (isa-debug-exit 0x10). Negative control: with the stub getpid returning 2, the same run printed FAIL (status=1) and exited 35.
Limits: backend is a stub (getpid constant 1, console via printk, exit via isa-debug-exit); user copy has no fault fixup, so no test touches a valid-range unmapped page; W11's proc adapter is not wired in (no allocator or scheduler exists on main to run it).

## 12. Compat decision for Archie/JJ: uname sysname
`uname` reports sysname "Axiovarn". Some software checks for "Linux" (autoconf scripts, Go/Rust runtime probes, some installers). Options: (a) keep "Axiovarn" and patch ports; (b) a build-time `AX_UNAME_SYSNAME` (not implemented yet; today it is hardcoded in handlers.c) defaulting to "Axiovarn"; (c) a per-process personality, "Linux" for processes started in Linux-compat mode (ties to ARCHITECTURE.md's Linux syscall layer). Nodename is fixed "axiovarn" until a hostname store exists. No change made; decision belongs to Archie/JJ.

## 13. Frame layout (rev 3) and the callee-saved registers
`ax_syscall_frame_t` is 128 bytes (16 qwords) and is the ABI between W12's asm stub and C; the header `_Static_assert`s every offset:

| off | field | off | field |
|---|---|---|---|
| 0 | nr (rax) | 72 | user_flags (r11) |
| 8..48 | arg[0..5] = rdi rsi rdx r10 r8 r9 | 80 | rbx |
| 56 | user_ip (rcx) | 88 | rbp |
| 64 | user_sp | 96, 104, 112, 120 | r12, r13, r14, r15 |

Offsets 0..72 are unchanged from rev 2, so an old 80-byte stub keeps working for plain syscalls, but it does NOT fill rbx..r15, and any code reading them (fork/clone children via `ax_enter_user_frame`) would see garbage from the kernel stack. Required stub change (W12): push r15, r14, r13, r12, rbp, rbx (in that order) after pushing nothing else and BEFORE `pushq %r11`, i.e. immediately after switching to the kernel stack; on return restore them from the frame (offsets 80..120) before SYSRET. A child created from a copy of the frame then resumes with the parent's callee-saved registers. The dispatcher and handlers never read or write these fields; only W11's clone path (`proc_clone_ex`) and `ax_enter_user_frame` do.

## 14. Binding to W11 and execve
`kernel/syscall/ops_wire.c` defines `ax_syscall_ops_proc` (getpid, getppid, exit, fork, clone, wait4, execve, fd_close, dup, dup2, set_tid_address bound to W11's `ax_proc_sys_*`) when `<ax/proc.h>` is present; it is an empty file on main. Compile-checked against agent/L05-W11's headers (clang -ffreestanding -Wall -Wextra -Werror, symbol `ax_syscall_ops_proc` present). execve needs no code here: `ax_proc_sys_execve` calls `proc_execve`, whose `exec_load` op is W13's `ax_exec_op_load` (W11's proc_sched.c sets it). Until L07 installs `ax_exec_set_file_reader`, execve returns -ENOSYS. Boot code copies `ax_syscall_ops_proc`, fills console/mm/vfs/copy/entropy ops, and calls `ax_syscall_init()`. HOST/compile checked only; not run in QEMU (no allocator or scheduler on main).

## 15. Native syscall 4096 `ax_procinfo` (W01 DRAFT, unconfirmed by Archie/JJ)
`ax_syscall_init` registers native slot `AX_SYS_NATIVE_FIRST` (4096, name "ax_procinfo", flag `AX_SCF_NATIVE`) outside `AX_LINUX_SYSCALLS`. Arguments: rdi = after_pid (u32), rsi = user buffer, rdx = buffer bytes, r10 = flags. Dispatcher checks, in order: backend present (else -ENOSYS); `flags == 0` and `after_pid` fits u32 (else -EINVAL); buffer range wholly below `AX_USER_TOP` (else -EFAULT, nothing written). It then calls `ops->procinfo(after_pid, ubuf, bytes, flags)`; the backend (W11's `ax_proc_sys_procinfo`, bound in `ops_wire.c` when `<ax/proc.h>` exists) checks `bytes >= record size`, fills records and returns the count. 4097 and every other native number is -ENOSYS (the 4096 number itself is W01's draft; if the decision changes, the slot moves). Host-tested: slot registered with the native flag; 4096 dispatches with the right args; 4097, 4095 and a 64-bit alias (`4096 + 2^32`) give -ENOSYS without reaching the backend; flags != 0, after_pid over u32 -> -EINVAL and out-of-range buffer -> -EFAULT, none reaching the backend; NULL backend -> -ENOSYS. Not QEMU-tested.

## 16. pipe, pipe2, dup3 (rev 5)
- `pipe` (22, what musl's `pipe()` calls on x86-64) and `pipe2` (293): dispatcher checks flags (subset of O_CLOEXEC | O_NONBLOCK | O_DIRECT, else -EINVAL) and the 8-byte user range (-EFAULT) first, then calls `ops->pipe2(int kfds[2], flags)`, copies both fds out, and if that copy faults closes both through `ops->fd_close` and returns -EFAULT. NULL op -> -ENOSYS. **Implementer: L07 (VFS) for the pipe object and file ops, installing the two fds with W11's `fd_install` (cloexec per flag); blocking read/write need W09's wait queues.** Nothing implements it yet.
- `dup3` (292): flags must be 0 or O_CLOEXEC (-EINVAL otherwise), old == new is -EINVAL (unlike dup2). Uses `ops->dup3` if present; otherwise flags == 0 falls back to `ops->dup2`, and O_CLOEXEC without a `dup3` op gives -ENOSYS rather than silently dropping the flag. **W11 should add a dup3 op (fd_dup2 plus a cloexec flag).**
- `rt_sigprocmask` / `rt_sigaction` remain accept-and-ignore stubs: they validate and return success, return a zero old set, and record nothing. musl's fork blocks and restores signals around the clone; with a zero old mask that round trip works, but signal masks are not tracked.
Host-tested: 12 new cases (91 total), see tests/host/syscall_test.c.

## 17. Consolidated status (what is real)
*Hand-written table from rev 6; the generated, grep-checkable table is section 26 and wins on any difference.*
Legend: **dispatcher** = the validation/ENOSYS logic in kernel/syscall, **backend** = the op behind `ax_syscall_ops_t`. HOST = host unit tests (ASan+UBSan, 108 cases, `tests/host/syscall/run.sh`). QEMU = ring 3 selftest (`tests/qemu/syscall-ring3/run.sh`), which uses a stub backend, so a QEMU entry proves the dispatcher path, not the real subsystem. Nothing beyond the ring 3 selftest has run in QEMU; no backend exists on main except the selftest stubs.

| nr | syscall | op | backend owner | dispatcher tested | backend status | QEMU |
|---|---|---|---|---|---|---|
| 0 | read | console_read (fd 0 while unbound) / fd_read | L06/L07 console; L07 `ax_sys_read` via W11 ctx adapter | HOST (both routes) | none real | NOT |
| 1 | write | console_write (fd 1,2 while unbound) / fd_write | L06/L07 console; L07 `ax_sys_write` | HOST (both routes) | stub (printk) | QEMU (stub backend, console route) |
| 2 | open | open | L07 vfs | HOST (path copy, EFAULT, empty) | none | NOT |
| 3 | close | fd_close | W11 (fd table) | HOST (passthrough, no-op EBADF) | W11 adapter, host only | NOT |
| 5 | fstat | fstat | L07 vfs | HOST | none | NOT |
| 9 | mmap | mmap | L04 mm | HOST (arg checks, passthrough) | none | NOT |
| 10 | mprotect | mprotect | L04 mm | HOST | none | NOT |
| 11 | munmap | munmap | L04 mm | HOST (ENOSYS only; alignment check untested for munmap) | none | NOT |
| 12 | brk | brk | L04 mm | HOST | none | NOT |
| 13 | rt_sigaction | (stub in dispatcher) | signal subsystem (nobody) | HOST (stub: accepts, delivers nothing) | STUB | NOT |
| 14 | rt_sigprocmask | (stub in dispatcher) | signal subsystem (nobody) | HOST (stub: accepts, masks nothing) | STUB | NOT |
| 16 | ioctl | (TCGETS/TIOCGWINSZ in dispatcher), ioctl, console_winsize | L06/L07 console; other cmds L07 | HOST | dispatcher part real; others none | QEMU (TCGETS fd1, ENOTTY fd5) |
| 20 | writev | same routing as write | L06/L07 | HOST (10+ cases) | stub (printk) | QEMU (stub backend) |
| 8 | lseek | lseek | L07 `ax_sys_lseek` | HOST | none | NOT |
| 83 | mkdir | mkdir | L07 `ax_sys_mkdir` | HOST | none | NOT |
| 217 | getdents64 | getdents64 | L07 `ax_sys_getdents64` | HOST | none | NOT |
| 22, 293 | pipe, pipe2 | pipe2, fd_close | L07 vfs/pipe, W09 wait queues | HOST | none | NOT |
| 32 | dup | dup | W11 | HOST (passthrough, no-op EBADF) | W11 adapter, host only | NOT |
| 33 | dup2 | dup2 | W11 | HOST (via dup3 fallback; no-op EBADF) | W11 adapter, host only | NOT |
| 292 | dup3 | dup3 (else dup2) | W11 (op to add) | HOST | none | NOT |
| 39 | getpid | getpid | W11 | HOST | stub constant 1 (QEMU); W11 adapter host only | QEMU (stub backend) |
| 110 | getppid | getppid | W11 | HOST (ENOSYS only) | W11 adapter, host only | NOT |
| 56 | clone | clone | W11 + W08 + W12 (frame) | HOST (forwards frame) | W11 adapter, host only | NOT |
| 57 | fork | fork | W11 + W08 + W12 (frame) | HOST (forwards frame) | stub (frame copy, QEMU); W11 adapter host only | QEMU (stub backend, frame round trip) |
| 59 | execve | execve | W11 -> W13 ax_exec_op_load; L07 file reader | HOST (path copy, EFAULT, forwards argv/envp/frame) | W13 glue host only; ENOSYS until reader | NOT |
| 60, 231 | exit, exit_group | exit | W11 (+ W08 die) | HOST | stub (QEMU debug exit); W11 host only | QEMU (stub backend) |
| 61 | wait4 | wait4 | W11 | HOST | stub (runs child, QEMU); W11 adapter host only | QEMU (stub backend) |
| 169 | reboot | shutdown | dispatcher validation real; backend W08/W11 + privilege check (unassigned) | HOST (11 cases) | test backend only (-DAX_TEST_BUILD) | QEMU (test backend, ends the run) |
| 63 | uname | (in dispatcher) | dispatcher | HOST | real (sysname decision open) | NOT |
| 87 | unlink | unlink | L07 vfs | HOST (ENOSYS only) | none | NOT |
| 158 | arch_prctl | set_fs_base, get_fs_base | W12 arch | HOST | none | NOT |
| 218 | set_tid_address | set_tid_address | W11 | HOST | W11 adapter, host only | NOT |
| 257 | openat | openat (else open) | L07 vfs | HOST | none | NOT |
| 267 | readlinkat | readlinkat | L07 vfs | HOST | none | NOT |
| 318 | getrandom | random_fill | L16 (T020): ax_rng_getrandom in main, assigned in no boot ops table | HOST (flag matrix, fake + real RNG) | real RNG in main; not installed, so ENOSYS at runtime | QEMU ring-3 test kmain only |
| 4096 | ax_procinfo (native, DRAFT) | procinfo | W11 (ax_proc_sys_procinfo) | HOST (9 cases) | W11 host only | NOT |
| other | anything unassigned incl. 512..4095, >8191, 64-bit aliases | - | dispatcher | HOST | real: -ENOSYS | QEMU (999, 0x100000027) |

Summary: 33 Linux numbers plus 1 native slot registered; 0 syscalls have a real backend running in QEMU; 6 dispatcher paths (write, writev, getpid, exit, ioctl TCGETS, unassigned numbers) are QEMU-tested against stub backends; 2 are stubs by design (rt_sigaction, rt_sigprocmask); getrandom is ENOSYS by decision until an entropy owner exists.

## 18. Fork round trip in QEMU (rev 6)
Pinned to W12 2b87739cd4 (stub saves rbx/rbp/r12-r15 in the frame; `ax_enter_user_frame`) + L04 565b8c77ae. The ring 3 program sets rbx, rbp, r12..r15 to markers, calls fork (57) and:
- child (rax == 0, resumed by `ax_enter_user_frame` from a copy of the fork frame) checks all six markers, then exit(7);
- parent (rax == 2) checks the markers survived the syscall, calls wait4(-1, &status), expects pid 2 and status 0x0700, and checks r15 again after the child ran.
Result (QEMU-TESTED, KVM+OVMF, rc=33): `AXV-TEST child exit status=7` then `AXV-TEST PASS syscall.ring3_dispatch ... pass=1 fail=0`. Negative controls (rc=35): zeroing r13 in the child's frame copy made the child exit 21 and the parent FAIL status=16; expecting child status 0x0800 gave FAIL status=16.
Scaffolding, not a process model: one shared address space (no COW), the child must not touch the user stack, there is no scheduler. `fork` only records the frame; `wait4` runs the child on a second kernel stack (`ax_usermode_set_kstack`) and `__builtin_longjmp`s back from the child's exit into the parent's wait4. It proves the dispatcher + frame ABI + `ax_enter_user_frame` path, not W11/W08 fork, which still needs an allocator, address-space clone and scheduler.

## 19. reboot(2) (nr 169) and ending a test run
Linux-compatible `reboot(magic1, magic2, cmd, arg)`; constants and `AX_SYS_reboot` from W01 (`ax/abi_types.h`, `ax/syscall.h`; W01 corrected one wrong magic2 value I had used, 852072454, to 85072278; a host test now rejects the old value). Dispatcher: low 32 bits of magic1 must be 0xfee1dead and magic2 one of the four Linux values (else -EINVAL); cmd must be POWER_OFF, HALT or RESTART (CAD_ON/OFF, RESTART2, SW_SUSPEND, KEXEC and unknown give -EINVAL); then `ops->shutdown(how, status)` (NULL -> -ENOSYS), where `status` is the low 32 bits of the 4th argument. Linux ignores that argument for these commands, so passing a verdict there is compatible; a normal build ignores it. **Permission: none yet. The backend must return -EPERM for unprivileged callers once uids exist (W01's ABI says so); today any process can power the machine off.**
Test backend: `kernel/syscall/ops_test_shutdown.c` exists only when compiled with `-DAX_TEST_BUILD`; `ax_test_shutdown(how, status)` writes isa-debug-exit 0x10 (status 0) or 0x11 (else), i.e. QEMU exit 33/35. A normal kernel contains no debug-exit code.
QEMU-TESTED: the ring 3 selftest now ends with reboot(POWER_OFF) instead of exit: bad magic1 -> -EINVAL, bad cmd -> -EINVAL, then POWER_OFF with verdict 0 prints `AXV-TEST reboot how=1 verdict=0 / PASS / END pass=1 fail=0` and QEMU exits 33. Negative control (verdict 1 in r10): FAIL, QEMU exit 35.

## 20. Real-fd ops (rev 7): read/write/lseek/getdents64/mkdir
Per L07's fs syscall layer (agent/L07-W14 8bdc89c, `ax_sys_*` taking an `ax_sys_ctx`). The dispatcher ops carry no process; W11's adapter must wrap `ax_sys_*` with the current process's ctx (fds, cwd, root, umask, cred). New ops: `fd_read(fd, kbuf, n)`, `fd_write(fd, kbuf, n)`, `lseek(fd, off, whence)`, `getdents64(fd, kbuf, count)`, `mkdir(kpath, mode)`, plus `fds_bound`. Dispatcher side: user ranges checked before any call; reads/writes use one bounce buffer of AX_IO_CHUNK (4096) and loop, stopping at a short count; a backend count larger than offered is clamped (read/write) or refused with -EINVAL (getdents64), never copied; fd above INT_MAX -> -EBADF; lseek whence above 4 -> -EINVAL; getdents64 count is capped at 4096 per call (callers loop); mkdir copies the path (-EFAULT / -ENOENT for empty / -ENAMETOOLONG).
Console routing: while `fds_bound == 0`, fd 0 -> `console_read`, fd 1,2 -> `console_write`, any other fd -> `fd_read`/`fd_write` (EBADF if NULL). When W11's fd table is bound, set `fds_bound = 1` and ALL fds, including 0..2, go through `fd_read`/`fd_write` (NULL -> -ENOSYS) and the console ops are no longer used by read/write/writev. The console shortcut stays until then, with tests for both modes.
HOST-TESTED (148 cases total). Not QEMU-tested (no VFS or fd table on main). Open: L07's NOTES point out that `ax_exec_file_reader_t` and the ops carry no process; and the errno enum in `ax/syscall.h` collides with vfs.h `#define`s (L05 is settling that with L07/W01; I changed nothing).

## 22. Shell interactive needs (gap list before the first real shell boot)
Source: W05's pty trace of `dash -i` (agent/L05-W05 5380f04, docs/SHELL-DECISION.md "Interactive and globbing syscall trace"): 32 syscalls, 23 for `sh -c` plus job control and globbing. Checked against W01's table (agent/L05-W01-merge) and this dispatcher (agent/L05-W10 98b6e69 + later). Columns: **handler** = registered in `ax_syscall_init` (otherwise the call returns -ENOSYS today, even if W01's table lists the number); **backend** = what stands behind the op.

**Correction to the working assumption:** fcntl, chdir, getcwd, kill, setpgid, getpgid, geteuid, stat, vfork and rt_sigreturn are in W01's table but have **no handler in this dispatcher**; they return -ENOSYS now. Having a number is not the same as being covered. L07's NOTES say getcwd, chdir, fcntl and stat are also not written on their side.

| syscall (nr) | needed for | handler | backend / status |
|---|---|---|---|
| read, write, open, close, dup2, pipe, execve, exit_group, brk, mmap, munmap, arch_prctl, set_tid_address, getpid, getppid, wait4 (basic), fork | `sh -c` set | yes | ops exist; real backends not running (section 17) |
| getdents64 (217) | glob (`echo /us*`) | yes | `ops->getdents64` -> L07 `ax_sys_getdents64` via W11 ctx adapter; HOST only |
| ioctl (16) TCGETS / TIOCGWINSZ | isatty, size | yes (console fds only) | real in dispatcher; non-console fd -> -ENOTTY |
| ioctl TIOCGPGRP / TIOCSPGRP | job control (dash calls TIOCSPGRP on every foreground switch) | **no**: unknown ioctl on a console fd returns -EINVAL, elsewhere -ENOTTY | needs a tty/session owner and a pgrp model: unassigned. Expect dash to report it cannot use job control, unverified |
| open("/dev/tty") | interactive startup | open exists | needs a /dev/tty node (L07 devfs / console): unassigned |
| fcntl (72): F_DUPFD with minimum fd 10, F_DUPFD_CLOEXEC, F_GETFD/F_SETFD (FD_CLOEXEC), F_GETFL/F_SETFL | dash moves its tty fd to >= 10 | **no** | fd table (W11) has cloexec flags but `fd_dup` takes the lowest free fd, no minimum: W11 must add `fd_dupfd(min, cloexec)`; I add an `fcntl` op and handler once W11 agrees |
| chdir (80), getcwd (79) | `cd`, `pwd` | **no** | cwd lives in the per-process ctx (L07 `ax_sys_ctx.cwd`); L07 has not written either; W11/L07 to provide, I add ops + path copy-in/out (getcwd needs a bounded copy-out and -ERANGE) |
| kill (62), incl. negative pid = process group | `kill %1`, job control | **no** | needs a signal subsystem and process groups: nobody owns them |
| setpgid (109), getpgid (121) (also getpgrp, setsid, getsid) | job control | **no** | needs pgid/session fields in W11's `ax_proc`; not there |
| rt_sigsuspend (130) | dash waits for SIGCHLD | **no** (number 130 is **missing from W01's AX_LINUX_SYSCALLS table**; W01 to add) | needs signal delivery: nobody owns it |
| rt_sigaction, rt_sigprocmask | startup | yes, but **stubs** (accept, record nothing, deliver nothing) | dash installs SIGCHLD/SIGINT handlers that will never run |
| rt_sigreturn (15) | returning from a signal handler | **no** | meaningless until signals exist |
| wait4 with WSTOPPED | job control | passed through unchanged | W11's `proc_wait4` handles WNOHANG; stopped children do not exist without signals |
| geteuid (107) (getuid, getgid, getegid too) | startup of the traced dash | **no** | cred is in L07's `ax_sys_ctx.cred` / W11 `ax_cred`: trivial op, nobody wired it; I can add `getuid` family handlers as soon as W11 exposes the cred |
| stat (4) (also lstat, newfstatat) | `[ -f ]`, glob type checks | **no** | L07 has fstat only; stat/lstat/fstatat "not written" per their NOTES |
| vfork (58) | dash jobs.c uses vfork | **no** | can map to clone(CLONE_VM|CLONE_VFORK) semantics or plain fork; W11/W08 decision. musl's fork is `clone` or `fork` |

**Counts:** of the 32 traced syscalls, 21 have a handler (2 of them stubs, 1 partial) and 11 have none: chdir, fcntl, getcwd, geteuid, getpgid, kill, rt_sigreturn, rt_sigsuspend, setpgid, stat, vfork. Nothing in the 32 has a backend running in QEMU.
**Important: even the non-interactive `sh -c` set (23 = the 32 minus ioctl, getdents64, getcwd, setpgid, getpgid, kill, rt_sigsuspend, chdir, read, per W05) contains 5 syscalls with no handler today: fcntl, geteuid, rt_sigreturn, stat, vfork.** A dash boot would hit -ENOSYS on them. (rt_sigreturn only runs if a handler is ever delivered, which the stub never does.)
**Order I suggest:** (1) non-interactive first: add handlers for geteuid/getuid family, stat family, getcwd, chdir, fcntl, vfork, which a plain `sh -c` or a script can hit (the `sh -c` set listed by W05 includes geteuid and stat); (2) tty plus job control (TIOCGPGRP/TIOCSPGRP, setpgid/getpgid, kill, rt_sigsuspend, signals, WSTOPPED) is one cluster that needs a signal and session owner first, and can wait: dash runs non-interactively without a tty.
Nothing in this section is implemented; it is a gap list only, and every "owner" above is a proposal for L05 to confirm.

### 22.1 Status after rev 8 (dispatcher side done, HOST-TESTED only)
Handlers and op slots now exist for: fcntl (F_DUPFD, F_DUPFD_CLOEXEC, F_GETFD, F_SETFD, F_GETFL, F_SETFL; other cmds -EINVAL without calling the backend; min fd and fd above INT_MAX rejected), getuid/geteuid/getgid/getegid (`ops->getid(AX_ID_*)`), umask (mask & 0777), setuid/setgid (-1 is -EINVAL, low 32 bits used), stat/lstat/newfstatat (one `ops->fstatat`; flags checked against AT_SYMLINK_NOFOLLOW|AT_NO_AUTOMOUNT|AT_EMPTY_PATH, empty path is -ENOENT unless AT_EMPTY_PATH, 144-byte buffer checked before the backend runs), getcwd (79; copies exactly the returned length, refuses 0 or > size from a lying backend), chdir (80), vfork.
Every op returns -ENOSYS while its backend is NULL. Backends: L07 `ax_sys_fstatat/chdir/getcwd` (agent/L07-W14 13ae22e, host only) and W11 adapters (fcntl via `ax_fd_get_flags/ax_fd_set_flags` plus a new min-fd dup, getid/umask/setuid/setgid from p->cred): **not wired yet**, nothing runs in QEMU.
**vfork == fork today.** `ax_do_vfork` calls `ops->fork` with the same frame. A correct vfork child only execs or exits, so a copy-on-fork child is a POSIX-permitted implementation. What is NOT provided: the parent is not suspended and memory is not shared. Revisit with CLONE_VFORK once W11/W08 can suspend the parent. (L05 decision.)
**rt_sigreturn stays unregistered (-ENOSYS) on purpose:** it is only reachable from a signal trampoline, and no signal is ever delivered (rt_sigaction is a stub). A stray call is a bug or abuse; Linux would force SIGSEGV, which needs the signal subsystem.
Still open: tty ioctls TIOCGPGRP/TIOCSPGRP, /dev/tty, setpgid/getpgid/getpgrp, kill, rt_sigsuspend (nr 130 missing from W01's table), WSTOPPED, real signals.
Tests: 178 host cases pass (30 new). Mutation checks (each makes exactly the named test fail): min-fd limit, unknown-cmd rejection, umask mask, stat buffer pre-check, getcwd length clamp, vfork->fork op, lstat flag.

## 24. ioctl staging contract (rev 9)
`ops->ioctl(int64_t fd, uint64_t cmd, void *kbuf)` is the dispatcher's layer above the fs op `int (*ioctl)(ax_inode*, ax_file*, unsigned long cmd, void *karg)` (L07). `kbuf` is **never a user address**. Four kinds of request (`ioc_table` and `ioc_classify` in handlers.c):
| kind | requests | what the op gets |
|---|---|---|
| OUT (staged, copied out after a result >= 0) | TCGETS 36 B, TIOCGWINSZ 8, TIOCGPGRP 4, TIOCGSID 4, TIOCOUTQ 4, FIONREAD 4; generic `_IOC` dir=read | zeroed 8-byte-aligned kernel buffer of exactly that size |
| IN (copied in before the call) | TCSETS/TCSETSW/TCSETSF 36, TIOCSWINSZ 8, TIOCSPGRP 4, FIONBIO 4, TIOCSTI 1 (pointer to a char), TIOCPKT 4 (pointer to int, pty master); generic dir=write | kernel buffer holding the user's bytes |
| NO-ARG | TIOCNOTTY, TIOCEXCL, TIOCNXCL, FIOCLEX, FIONCLEX | `kbuf == NULL`, the user value is ignored |
| **BY VALUE** | TIOCSCTTY (steal flag), TCSBRK, TCXONC, TCFLSH, TIOCSIG | `kbuf = (void *)(uintptr_t)value`: **an integer, not a pointer**; nothing staged, copied or range checked (TIOCSIG has `_IOW` bits but Linux takes its int by value) |
Generic decode (dir bits 30..31, size bits 16..29) covers FAT_IOCTL_*, FS_IOC_GETFLAGS/SETFLAGS, TCGETS2 (44 B out): staged size <= 4096 else -EINVAL, size 0 = no-arg. A legacy request (no dir bits) not in the table is -ENOTTY and the op is not called. Not by-value / not listed: TIOCMGET/TIOCMSET, TIOCGETD/SETD, TCGETA family: -ENOTTY until someone needs them (BY-VALUE membership of each listed request is from Linux's tty_ioctl semantics as I know them; TIOCSIG's by-value use is believed from Linux tty_ioctl semantics, unrun: I did not run it against a host kernel).
Order of checks: fd > INT_MAX (so -1) -> -EBADF; console fast path (TCGETS/TIOCGWINSZ on fds 0..2) only while `fds_bound == 0`; no op: bound -> -ENOSYS, unbound console fd -> -ENOTTY, unbound fd 3.. -> -EBADF; classify (-ENOTTY/-EINVAL); IN/OUT: NULL or bad range -> -EFAULT **before the op runs**; copy-in fault -> -EFAULT before the op; OUT copy-out fault -> -EFAULT after the op ran (a prefix of the user buffer may already have been written); op error -> passed through, nothing copied out; results below -4095 -> -EINVAL. Request numbers missing from abi_types.h (merge9) are `#ifndef`-guarded fallbacks in syscall_dispatch.h with Linux's values.
Status: HOST-TESTED only (stub op; no tty/vfs backend in main). The ring-3 selftest's fd 5 check now expects -EBADF.

## 25. getrandom flags (rev 9)
`ax_do_getrandom`: flags are taken as a 32-bit `unsigned int` (upper register bits ignored, as Linux); bits outside {GRND_NONBLOCK, GRND_RANDOM, GRND_INSECURE} -> -EINVAL; GRND_RANDOM|GRND_INSECURE together -> -EINVAL (mutually exclusive); flags are checked before the pointer; count 0 returns 0 (a kernel-half pointer is still -EFAULT, user-top pointer is accepted, as the host does); one call is capped at 33554431 bytes. Oracle: a probe program run with `syscall(SYS_getrandom, ...)` on the dev machine (Linux 7.2.15), results mirrored in 16 host tests (`getrandom_*`). **Backend contract (T020 is in main: `kernel/include/ax/random.h`, `kernel/core/random.c`; no boot code installs the ops table yet):** `ops->random_fill` has exactly the signature of L16's `long ax_rng_getrandom(void *buf, size_t n, unsigned flags)` (T020, L16-W02, `kernel/include/ax/random.h`): the handler passes its VALIDATED flags unchanged, in chunks of at most 256 bytes (`AX_GETRANDOM_CHUNK` == `AX_RNG_GETRANDOM_MAX`), and expects exactly `n` or -errno; unseeded without INSECURE is the backend's -EAGAIN (with or without NONBLOCK); unseeded + INSECURE bytes are best effort and NOT cryptographically secure. Chunk rules: error after progress -> bytes done so far; copy-out fault mid-way -> bytes copied so far (first chunk: -EFAULT); -EAGAIN on the first chunk -> -EAGAIN and the user buffer is untouched; a backend that returns anything but the chunk size -> -EINVAL (backend bug). The handler does not include `<ax/random.h>` (it only uses the op); the ops table is not installed by any boot code on main (kernel/core/main.c never calls `ax_syscall_init`; `ops_wire.c` compiles to nothing), so `.random_fill = ax_rng_getrandom` is assigned only in the QEMU ring-3 selftest, and `random_boot_init()` (which seeds the RNG) is not called by the default kmain either: the RNG is UNSEEDED at runtime. Host test: the fake of the contract plus the REAL `kernel/core/random.c` linked in (unseeded: -EAGAIN for flags without INSECURE, 16 non-zero best-effort bytes with INSECURE, NOT secure; seeded with a fixed test seed: 16/600 bytes, calls differ), and a compile-time negative control that a no-flags op does not match. QEMU ring 3: getrandom(INSECURE)=16 non-zero, RANDOM|INSECURE=-EINVAL, NONBLOCK=-EAGAIN (unseeded) or 16 (seeded, `-DAX_RNG_BOOT_INIT`), the guest reports which. W10 implements no RNG. With the op NULL (today's main) getrandom returns -ENOSYS for every call, including the flag checks. Not verified: blocking until seeded (the backend returns -EAGAIN instead; no waitqueue).

## 26. Status table of the syscall subset (T014)
Generated from tree state `e932d6d454b02503c064dc61dd40d23c48137dc6` by `tests/host/syscall/status_table.py`; `status_table.py --check` fails if this section differs from a fresh generation (that line is ignored), `--write` regenerates it. Every cell is read from files, so each is checkable by grep.
**The subset:** `AX_LINUX_SYSCALLS` in `kernel/include/ax/syscall.h` has 109 entries, plus the native `ax_procinfo` (4096) as the last row. **Counts:** 61 rows have a handler (60 Linux entries + the native one); 49 Linux entries have none and return -ENOSYS; of the 61 registered handlers 1 need no backend op (answered inside the dispatcher), 59 depend on a backend op that is **not in main**, 1 depend on an op whose implementation IS in main but that no boot code installs (`getrandom` -> `ax_rng_getrandom`, L16 T020; its only assignment is the QEMU ring-3 test kmain), and **0 have an installed backend**: no code in main calls `ax_syscall_init` (`kernel/core/main.c` does not) and `kernel/syscall/ops_wire.c` compiles to nothing because `kernel/include/ax/proc.h` is not in main; the only other op wiring is the test-only `shutdown`.
Columns: **handler** = `REG(AX_SYS_<name>, ax_do_...)` in `kernel/syscall/handlers.c` with its line (`rg 'REG\(AX_SYS_<name>,' kernel/syscall/handlers.c`). **ops used and backend status** = every `OPS->field` reachable from the handler through helpers in handlers.c, each with its owner; `random_fill` is the L16 (T020) `ax_rng_getrandom` contract, an op that is NULL in main because the header is not in main. **host test** = number of `check("...")` cases in `tests/host/syscall/syscall_test.c` whose statement or setup lines mention `AX_SYS_<name>` (a lower bound), one example name; all use stub backends. **QEMU** = the number is loaded into eax in `tests/qemu/syscall-ring3/selftest.c` (test `syscall.ring3_dispatch`, stub backends, `tests/qemu/syscall-ring3/run.sh`): proves the entry/dispatch path for that number, not a real backend.

| nr | syscall | numbered | handler (handlers.c line) | ops used and backend status | host test | QEMU |
|---|---|---|---|---|---|---|
| 0 | read | yes | ax_do_read (line 761) | console_read: not in main (console (L06/L07)); fd_read: not in main (L07 vfs) | 14 cases, e.g. read_ok | syscall.ring3_dispatch (stub backends) |
| 1 | write | yes | ax_do_write (line 762) | console_write: not in main (console (L06/L07)); fd_write: not in main (L07 vfs) | 18 cases, e.g. write_ok | syscall.ring3_dispatch (stub backends) |
| 2 | open | yes | ax_do_open (line 763) | open: not in main (L07 vfs) | 4 cases, e.g. open_without_backend_enosys | none |
| 3 | close | yes | ax_do_close (line 764) | fd_close: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. close_without_backend_ebadf | none |
| 4 | stat | yes | ax_do_stat (line 793) | fstatat: not in main (L07 vfs) | 6 cases, e.g. stat_copies_144_bytes | none |
| 5 | fstat | yes | ax_do_fstat (line 814) | fstat: not in main (L07 vfs) | 4 cases, e.g. fstat_ok | none |
| 6 | lstat | yes | ax_do_lstat (line 794) | fstatat: not in main (L07 vfs) | 1 cases, e.g. lstat_sets_nofollow | none |
| 7 | poll | yes | no -> -ENOSYS | - | none | none |
| 8 | lseek | yes | ax_do_lseek (line 782) | lseek: not in main (L07 vfs) | 4 cases, e.g. lseek_passthrough | none |
| 9 | mmap | yes | ax_do_mmap (line 765) | mmap: not in main (mm (L04)) | 1 cases, e.g. mmap_passthrough_with_fd_minus1 | none |
| 10 | mprotect | yes | ax_do_mprotect (line 816) | mprotect: not in main (mm (L04)) | 2 cases, e.g. mprotect_unaligned_einval | none |
| 11 | munmap | yes | ax_do_munmap (line 817) | munmap: not in main (mm (L04)) | 1 cases, e.g. munmap_noop_backend_enosys | none |
| 12 | brk | yes | ax_do_brk (line 766) | brk: not in main (mm (L04)) | 2 cases, e.g. brk_passthrough | none |
| 13 | rt_sigaction | yes | ax_do_rt_sigaction (line 823) | rt_sigaction: not in main (W11 adapter ax_proc_sys_*) | 6 cases, e.g. sigaction_stub_accepts_and_zeroes_old | none |
| 14 | rt_sigprocmask | yes | ax_do_rt_sigprocmask (line 824) | rt_sigprocmask: not in main (W11 adapter ax_proc_sys_*) | 4 cases, e.g. sigprocmask_bad_how | none |
| 15 | rt_sigreturn | yes | no -> -ENOSYS | - | 1 cases, e.g. rt_sigreturn_intentionally_enosys (ENOSYS only) | none |
| 16 | ioctl | yes | ax_do_ioctl (line 815) | console_winsize: not in main (console (L06/L07)); console_write: not in main (console (L06/L07)); ioctl: not in main (tty/devfs ioctl (L07 T021, unassigned in main)) | 17 cases, e.g. ioctl_tcgets_console | syscall.ring3_dispatch (stub backends) |
| 17 | pread64 | yes | no -> -ENOSYS | - | none | none |
| 18 | pwrite64 | yes | no -> -ENOSYS | - | none | none |
| 19 | readv | yes | no -> -ENOSYS | - | none | none |
| 20 | writev | yes | ax_do_writev (line 799) | console_write: not in main (console (L06/L07)); fd_write: not in main (L07 vfs) | 16 cases, e.g. writev_ok | syscall.ring3_dispatch (stub backends) |
| 21 | access | yes | no -> -ENOSYS | - | none | none |
| 22 | pipe | yes | ax_do_pipe (line 778) | fd_close: not in main (W11 adapter ax_proc_sys_*); pipe2: not in main (L07 vfs) | 5 cases, e.g. pipe_ok_writes_two_fds | none |
| 23 | select | yes | no -> -ENOSYS | - | none | none |
| 24 | sched_yield | yes | no -> -ENOSYS | - | none | none |
| 25 | mremap | yes | no -> -ENOSYS | - | none | none |
| 28 | madvise | yes | no -> -ENOSYS | - | none | none |
| 32 | dup | yes | ax_do_dup (line 811) | dup: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. dup_without_backend_ebadf | none |
| 33 | dup2 | yes | ax_do_dup2 (line 812) | dup2: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. dup2_without_backend_ebadf | none |
| 35 | nanosleep | yes | no -> -ENOSYS | - | none | none |
| 39 | getpid | yes | ax_do_getpid (line 767) | getpid: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. getpid | syscall.ring3_dispatch (stub backends) |
| 56 | clone | yes | ax_do_clone (line 768) | clone: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. clone_forwards_frame | none |
| 57 | fork | yes | ax_do_fork (line 769) | fork: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. fork_without_backend_enosys | syscall.ring3_dispatch (stub backends) |
| 58 | vfork | yes | ax_do_vfork (line 798) | fork: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. vfork_calls_fork_op_with_frame | none |
| 59 | execve | yes | ax_do_execve (line 770) | execve: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. execve_copies_path_and_forwards_argv_envp_frame | none |
| 60 | exit | yes | ax_do_exit (line 771) | exit: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. exit_masks_status | syscall.ring3_dispatch (stub backends) |
| 61 | wait4 | yes | ax_do_wait4 (line 772) | wait4: not in main (W11 adapter ax_proc_sys_*) | 7 cases, e.g. wait4_copies_status | syscall.ring3_dispatch (stub backends) |
| 62 | kill | yes | ax_do_kill (line 807) | kill: not in main (W11 adapter ax_proc_sys_*) | 14 cases, e.g. kill_family_null_slots_enosys | syscall.ring3_dispatch (stub backends) |
| 63 | uname | yes | ax_do_uname (line 822) | none needed (handled inside the dispatcher) | 1 cases, e.g. uname | none |
| 72 | fcntl | yes | ax_do_fcntl (line 785) | fcntl: not in main (W11 adapter ax_proc_sys_*) | 7 cases, e.g. fcntl_dupfd_passes_min_fd | none |
| 73 | flock | yes | no -> -ENOSYS | - | none | none |
| 74 | fsync | yes | no -> -ENOSYS | - | none | none |
| 77 | ftruncate | yes | no -> -ENOSYS | - | none | none |
| 78 | getdents | yes | no -> -ENOSYS | - | none | none |
| 79 | getcwd | yes | ax_do_getcwd (line 796) | getcwd: not in main (L07 vfs) | 6 cases, e.g. getcwd_returns_len_incl_nul_and_copies | none |
| 80 | chdir | yes | ax_do_chdir (line 797) | chdir: not in main (L07 vfs) | 4 cases, e.g. chdir_copies_path | none |
| 81 | fchdir | yes | no -> -ENOSYS | - | none | none |
| 82 | rename | yes | no -> -ENOSYS | - | 1 cases, e.g. unimplemented_linux_nr_enosys (ENOSYS only) | none |
| 83 | mkdir | yes | ax_do_mkdir (line 784) | mkdir: not in main (L07 vfs) | 3 cases, e.g. mkdir_copies_path_and_mode | none |
| 84 | rmdir | yes | no -> -ENOSYS | - | none | none |
| 85 | creat | yes | no -> -ENOSYS | - | none | none |
| 86 | link | yes | no -> -ENOSYS | - | none | none |
| 87 | unlink | yes | ax_do_unlink (line 800) | unlink: not in main (L07 vfs) | 1 cases, e.g. unlink_without_backend_enosys | none |
| 88 | symlink | yes | no -> -ENOSYS | - | none | none |
| 89 | readlink | yes | no -> -ENOSYS | - | none | none |
| 90 | chmod | yes | no -> -ENOSYS | - | none | none |
| 91 | fchmod | yes | no -> -ENOSYS | - | none | none |
| 92 | chown | yes | no -> -ENOSYS | - | none | none |
| 93 | fchown | yes | no -> -ENOSYS | - | none | none |
| 94 | lchown | yes | no -> -ENOSYS | - | none | none |
| 95 | umask | yes | ax_do_umask (line 790) | umask: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. umask_masks_to_0777 | none |
| 96 | gettimeofday | yes | no -> -ENOSYS | - | none | none |
| 97 | getrlimit | yes | no -> -ENOSYS | - | none | none |
| 98 | getrusage | yes | no -> -ENOSYS | - | none | none |
| 100 | times | yes | no -> -ENOSYS | - | none | none |
| 102 | getuid | yes | ax_do_getuid (line 786) | getid: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. getuid_family_maps_which | none |
| 104 | getgid | yes | ax_do_getgid (line 788) | getid: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. getuid_family_maps_which | none |
| 105 | setuid | yes | ax_do_setuid (line 791) | setuid: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. setuid_minus1_einval | none |
| 106 | setgid | yes | ax_do_setgid (line 792) | setgid: not in main (W11 adapter ax_proc_sys_*) | none | none |
| 107 | geteuid | yes | ax_do_geteuid (line 787) | getid: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. getuid_family_maps_which | none |
| 108 | getegid | yes | ax_do_getegid (line 789) | getid: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. getuid_family_maps_which | none |
| 109 | setpgid | yes | ax_do_setpgid (line 802) | setpgid: not in main (W11 adapter ax_proc_sys_*) | 10 cases, e.g. setpgid_ids_reach_backend_exactly | none |
| 110 | getppid | yes | ax_do_getppid (line 801) | getppid: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. getppid_without_backend_enosys | none |
| 111 | getpgrp | yes | ax_do_getpgrp (line 804) | getpgrp: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. getpgrp_returns_the_id | syscall.ring3_dispatch (stub backends) |
| 112 | setsid | yes | ax_do_setsid (line 805) | setsid: not in main (W11 adapter ax_proc_sys_*) | 3 cases, e.g. setsid_returns_the_new_sid | none |
| 113 | setreuid | yes | no -> -ENOSYS | - | none | none |
| 114 | setregid | yes | no -> -ENOSYS | - | none | none |
| 115 | getgroups | yes | no -> -ENOSYS | - | none | none |
| 116 | setgroups | yes | no -> -ENOSYS | - | none | none |
| 121 | getpgid | yes | ax_do_getpgid (line 803) | getpgid: not in main (W11 adapter ax_proc_sys_*) | 6 cases, e.g. getpgid_returns_the_id | syscall.ring3_dispatch (stub backends) |
| 124 | getsid | yes | ax_do_getsid (line 806) | getsid: not in main (W11 adapter ax_proc_sys_*) | 4 cases, e.g. getsid_returns_the_id_pid_decoded | none |
| 131 | sigaltstack | yes | no -> -ENOSYS | - | none | none |
| 158 | arch_prctl | yes | ax_do_arch_prctl (line 818) | get_fs_base: not in main (arch (W12)); set_fs_base: not in main (arch (W12)) | 3 cases, e.g. arch_prctl_set_get_fs | none |
| 186 | gettid | yes | no -> -ENOSYS | - | none | none |
| 202 | futex | yes | no -> -ENOSYS | - | none | none |
| 218 | set_tid_address | yes | ax_do_set_tid_address (line 819) | set_tid_address: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. set_tid_address | none |
| 217 | getdents64 | yes | ax_do_getdents64 (line 783) | getdents64: not in main (L07 vfs) | 7 cases, e.g. getdents64_ok | none |
| 228 | clock_gettime | yes | no -> -ENOSYS | - | none | none |
| 229 | clock_getres | yes | no -> -ENOSYS | - | none | none |
| 230 | clock_nanosleep | yes | no -> -ENOSYS | - | none | none |
| 231 | exit_group | yes | ax_do_exit_group (line 773) | exit: not in main (W11 adapter ax_proc_sys_*) | 1 cases, e.g. exit_group_whole | syscall.ring3_dispatch (stub backends) |
| 257 | openat | yes | ax_do_openat (line 813) | open: not in main (L07 vfs); openat: not in main (L07 vfs) | 1 cases, e.g. openat_dirfd_forwarded | none |
| 258 | mkdirat | yes | no -> -ENOSYS | - | none | none |
| 263 | unlinkat | yes | no -> -ENOSYS | - | none | none |
| 264 | renameat | yes | no -> -ENOSYS | - | none | none |
| 262 | newfstatat | yes | ax_do_newfstatat (line 795) | fstatat: not in main (L07 vfs) | 3 cases, e.g. newfstatat_dirfd_flags | none |
| 267 | readlinkat | yes | ax_do_readlinkat (line 821) | readlinkat: not in main (L07 vfs) | 1 cases, e.g. readlinkat_real | none |
| 269 | faccessat | yes | no -> -ENOSYS | - | none | none |
| 268 | fchmodat | yes | no -> -ENOSYS | - | none | none |
| 273 | set_robust_list | yes | no -> -ENOSYS | - | none | none |
| 293 | pipe2 | yes | ax_do_pipe2 (line 779) | fd_close: not in main (W11 adapter ax_proc_sys_*); pipe2: not in main (L07 vfs) | 3 cases, e.g. pipe2_ok_cloexec | none |
| 292 | dup3 | yes | ax_do_dup3 (line 780) | dup2: not in main (W11 adapter ax_proc_sys_*); dup3: not in main (W11 adapter ax_proc_sys_*) | 5 cases, e.g. dup3_same_fd_einval | none |
| 302 | prlimit64 | yes | no -> -ENOSYS | - | none | none |
| 318 | getrandom | yes | ax_do_getrandom (line 820) | random_fill: implemented in main, not installed (L16 T020 ax_rng_getrandom in kernel/core/random.c; assigned only in the QEMU ring-3 test kmain, in no boot ops table) | 34 cases, e.g. getrandom_fills | syscall.ring3_dispatch (stub backends) |
| 169 | reboot | yes | ax_do_reboot (line 781) | shutdown: test build only (test only (ops_test_shutdown.c, -DAX_TEST_BUILD)) | 1 cases, e.g. reboot_poweroff_ok_status_forwarded | syscall.ring3_dispatch (stub backends) |
| 130 | rt_sigsuspend | yes | ax_do_rt_sigsuspend (line 810) | rt_sigsuspend: not in main (W11 adapter ax_proc_sys_*) | 2 cases, e.g. sigsuspend_null_slot_enosys | syscall.ring3_dispatch (stub backends) |
| 160 | setrlimit | yes | no -> -ENOSYS | - | none | none |
| 200 | tkill | yes | ax_do_tkill (line 808) | tkill: not in main (W11 adapter ax_proc_sys_*) | 5 cases, e.g. tkill_reaches_backend | none |
| 234 | tgkill | yes | ax_do_tgkill (line 809) | tgkill: not in main (W11 adapter ax_proc_sys_*) | 3 cases, e.g. tgkill_reaches_backend | none |
| 4096 | ax_procinfo (native) | yes (native range) | ax_do_procinfo | procinfo: not in main (W11 adapter ax_proc_sys_*) | yes | none |

Not verified by this table: whether a backend meets the dispatcher's contract (needs the backend in main), signal/job-control semantics (rt_sigaction and rt_sigprocmask are accept-and-ignore stubs), anything under QEMU with a real backend. -ENOSYS entries are gaps, not ABI promises (docs/SYSCALL-ABI.md).

## 27. Final result guard (restart codes never reach ring 3) - TEMPORARY
`ax_syscall_final_guard(nr, r)` (kernel/syscall/dispatch.c) is the last step of `ax_syscall_dispatch` for EVERY handler result, so it covers every backend op too. Kernel-internal codes must not reach user space as bogus errnos:
| value `r` | result | note |
|---|---|---|
| -512 ERESTARTSYS, -513 ERESTARTNOINTR, -514 ERESTARTNOHAND, -516 ERESTART_RESTARTBLOCK | -EINTR | numbers from `<ax/errno_internal.h>` |
| -515 ENOIOCTLCMD | -ENOTTY for ioctl (Linux-faithful), -EINVAL for every other syscall | the ONLY difference to W11's `ax_proc_syscall_final_guard` |
| every other value in [-4095, -512] | -EINVAL | not an errno (Linux errnos stop at 133); same as W11's guard |
| -511 .. -134 (gap) | unchanged | DECISION, not a Linux fact: nothing maps it, no consumer is known; recorded so a later change is deliberate |
| >= 0, -133 .. -1, < -4095 | unchanged | per-op rules such as 'results < -4095 -> -EINVAL' are separate and run before the guard |
**TEMPORARY.** TODO(T025 + W12 ax_user_regs): once the signal delivery hook exists, the restart codes must restart the syscall through the user-return path (rewind rip to the `syscall` instruction) instead of becoming -EINTR; remove the mapping then. The dispatcher does not call proc's guard (proc.h is not in main); W11's guard stays as proc's own backstop. Host tests: border rows (-4096, -4095, -516..-511, -134, -133, 0, 1), the whole range -4200..5 against a LABELLED COPY of W11's described mapping (equal except ioctl -515; to be diffed against the real function when proc lands), and all codes through wait4, read, getrandom and ioctl handlers. Mutations: dropping -516, range off by one at either end, mapping the -511 gap, removing the ioctl special case, not applying the guard: each fails named tests.

## 28. Signal syscalls: PROBED vs BELIEVED (host Linux 7.2.15)
"PROBED" = a small program was run on the dev machine (host Linux 7.2.15) and printed the result; nothing was delivered to any process. "BELIEVED" = from reading Linux behaviour, NOT run: do not upgrade without a probe.
| call | result | label |
|---|---|---|
| rt_sigaction(sig as C int) | the low 32 bits count: `2^32\|10` is SIGUSR1, `2^32\|0` is EINVAL; 0 and 65 EINVAL, 64 ok | PROBED |
| rt_sigaction sigsetsize 4 or 16 | EINVAL, even with NULL pointers | PROBED |
| rt_sigaction(9 or 19, new != NULL) | EINVAL; query only (new NULL) is ok | PROBED |
| rt_sigaction new action at an unmapped pointer | EFAULT (the pointer is really read, a range check is not enough) | PROBED |
| rt_sigprocmask(how as C int) | `2^32\|SIG_SETMASK` valid; how outside 0..2 is EINVAL only when a set is given (bad how with NULL set returns 0) | PROBED |
| rt_sigprocmask sigsetsize 4 or 16 | EINVAL first, even with NULL pointers | PROBED |
| rt_sigprocmask set or oldset at an unmapped pointer | EFAULT | PROBED (set); oldset BELIEVED |
c2 (this commit) made the INTERNAL accept-and-ignore handlers follow this table: before, `sig` and `how` were compared as full 64-bit values (a mismatch for the high-bits cases) and `act`/`set` were only range-checked (an unmapped pointer returned 0 instead of EFAULT). The comparison of the internal rt_sigprocmask against the probe table found exactly: how as 64-bit, set not read; everything else (size first, how only with a set, old zero-fill) already matched.

## 29. Process-group, kill and signal slots (c3-c6)
Ops slots (types exactly W11's `ax_proc_sys_*` adapters, kernel/include/ax/proc.h on agent/L05-W11-sig1; NOT in main): `setpgid getpgid getpgrp setsid getsid kill tkill tgkill rt_sigaction rt_sigprocmask rt_sigsuspend`. All NULL in every boot table (no proc backend in main): NULL = -ENOSYS, except rt_sigaction/rt_sigprocmask, where NULL keeps the internal accept-and-ignore handlers of section 28 and a non-NULL slot REPLACES them completely (they cannot both run). `struct ax_proc_sigact` is only forward-declared in syscall_dispatch.h; the dispatcher stages 32 bytes (4 x u64 handler, flags, restorer, mask) and never dereferences it.
**Dispatcher rules (PROBED, section 28 table)**: ids/sig/how are C ints (low 32 bits, sign-extended); setpgid pid<0 or pgid<0 EINVAL; getpgid/getsid pid<0 ESRCH; kill sig outside 0..64 EINVAL, pid INT_MIN ESRCH (sig 0 is the existence probe and reaches the backend; pid 0, -1, < -1 reach the backend); tkill tid<=0 EINVAL; tgkill tgid<=0 or tid<=0 EINVAL; rt_sigaction/rt_sigprocmask staging as in the slot comment. Results: id ops return the id (>=0) or -errno, 0-returning ops 0 or -errno; a positive result of a 0-returning op or one below -4095 is a backend bug -> -EINVAL; restart codes reach the section 27 guard.
**BACKEND behaviour (W11, recorded here, NOT checked by the dispatcher)**: without a current process every adapter returns -ESRCH; kill implements pid 0 / -1 / < -1 and INT_MIN itself (defence); tkill/tgkill/setpgid/getpgid/getsid do their own EINVAL/ESRCH checks (defence, duplicates the dispatcher's); NULL knew/kold/kset/koldset are accepted; a handler other than DFL/IGN without SA_RESTORER is rejected with -EINVAL (a DEVIATION from Linux x86-64, which does not reject it at sigaction time); the stored action mask has SIGKILL/SIGSTOP stripped; kold returns the stored copy; rt_sigsuspend returns -EINTR or, when a handler must run, the internal -ERESTARTNOHAND (-514, which the section 27 guard turns into -EINTR until the delivery hook exists).
**BELIEVED, not probed (do not upgrade without a probe)**: setsid returns EPERM when the caller is already a process group leader; SIGKILL/SIGSTOP are silently removed from a blocked mask by the backend; a bad old-action/old-set pointer after the backend already installed the new action/mask is -EFAULT and the change is NOT rolled back (the dispatcher copies out after the call and does not undo it).

**Oracle re-check (c7):** `tests/host/syscall/probe_signals.sh` builds and runs `probe_signals.c` against the HOST Linux (38 cases, all PROBED rows of the table above that can be tested without side effects: kill/tkill/tgkill sig and id limits, INT_MIN, getpgid/getsid/setpgid limits, rt_sigaction/rt_sigprocmask/rt_sigsuspend size, sig, how and EFAULT rules). Safety: PR_SET_DUMPABLE 0 and RLIMIT_CORE 0 set first, PR_GET_DUMPABLE printed and the run aborts (exit 3) unless it is 0; no signal is delivered (sig 0 or invalid only), no kill/tkill/tgkill with pid <= 0 except INT_MIN, no blocking call, no raise/abort, no setsid (so setsid EPERM stays BELIEVED); runs in a scratch cwd, prints coredumpctl line counts before/after. Manual tool, not in run-all (it tests the host kernel, not Axiovarn).

**mmap address hints (follows the shared user range predicate, usercheck):** `len == 0` EINVAL. Without MAP_FIXED/MAP_FIXED_NOREPLACE the address is advisory: a hint the range predicate rejects (below 0x10000, kernel half, past the top) is ignored and the backend is called with 0 (PROBED host Linux 7.2.15: hints 0x1000, 0x8, kernel-half all succeed at another address). With MAP_FIXED/MAP_FIXED_NOREPLACE: unaligned -> EINVAL, below 0x10000 (including 0) -> EPERM (like mmap_min_addr for an unprivileged caller), kernel half or out of range -> ENOMEM (all three PROBED). BELIEVED, not probed: the order of the checks for an address that is both unaligned and low/out of range (alignment first here); FIXED past the host's top succeeded on the host because its address space is larger than 47 bits, so ENOMEM for a past-the-top FIXED is our own 47-bit decision, not a probe result.
