<!-- SPDX-License-Identifier: MIT -->
# Syscall ABI (x86-64)

Status: draft by L05-W01 for T010. Header: `kernel/include/ax/syscall.h`. Check: `userspace/tests/abi-check`.
Nothing here is QEMU-tested yet; no kernel syscall layer exists (T008 unclaimed).

## Register convention
Same as Linux x86-64, so unmodified musl `syscall_arch.h` applies.
- Entry: `syscall` instruction from ring 3.
- rax = syscall number. Arguments: rdi, rsi, rdx, r10, r8, r9 (max 6). Note r10, not rcx.
- Return in rax. If rax is in [-4095, -1] it is `-errno`; otherwise it is the result.
- rcx and r11 are clobbered by the instruction (return rip, rflags). All other registers are preserved.
- No stack arguments. The kernel must not rely on the user stack at entry.

## Number space
| Range | Use |
|---|---|
| 0..511 | Linux-compatible. Same numbers and semantics as Linux x86-64. Only the subset in `AX_LINUX_SYSCALLS` may be implemented (109 now; 107 before tkill and tgkill were added). |
| 512..4095 | Reserved for future Linux numbers. Always ENOSYS. |
| 4096..8191 | Axiovarn native. Empty. New native numbers are appended, never reused. |
| above 8191 | Reserved. ENOSYS. |

Linux-compatible numbers must never be repurposed. The x32 bit (0x40000000) is not supported: ENOSYS.
Adding a syscall to the subset: add `X(name, nr)` to the header; `abi-check` verifies it against the host's `asm/unistd_64.h`.

## errno
Values are identical to Linux x86-64 (1..133), exposed as `AX_E*`. `AX_EWOULDBLOCK == AX_EAGAIN`, `AX_EDEADLOCK == AX_EDEADLK`. Kernel handlers return `-AX_Exxx`. Userspace libc maps negative returns in [-4095,-1] to errno.

## ENOSYS policy
- Any number not in the implemented table (unknown, reserved, in the Linux subset but not yet implemented, or out of range) returns `-AX_ENOSYS` (-38).
- No signal is raised, no process kill. Callers (musl) fall back on ENOSYS.
- The kernel should log once per number at debug level (rate limited) so missing syscalls are discoverable.
- A listed-but-unimplemented subset entry is a gap to be closed, not an ABI promise; the dispatcher table (W10) tracks which are implemented.

## Not defined here
Dispatcher internals, handler signature, user pointer validation: W10, `docs/SYSCALL-KERNEL.md`. Struct layouts (stat, etc.) follow Linux x86-64 and will be listed when the first handler needing them lands.

## Verification (HOST-TESTED)
`python3 userspace/tests/abi-check/abi-check.py` compares numbers and errnos to `/usr/include/asm/unistd_64.h` and `asm-generic/errno*.h`. Also `compile-check.c` with gcc -std=c11 -Wall -Wextra -Werror.

## Limits
`AX_PATH_MAX` 4096 (including NUL), `AX_NAME_MAX` 255. Same as Linux.

## DRAFT (NOT CONFIRMED by Archie/JJ): native process listing `ax_procinfo`
Status: DRAFT. Nothing here is a decision until Archie/JJ confirm. Not in the header's `AX_NATIVE_SYSCALLS` table; the struct is in `abi_types.h` under a DRAFT marker. HOST-TESTED means only the layout asserts.

Motivation: toybox `ps` needs process information and there is no procfs yet. The plan is a procfs with T009, after which this call is optional. This call needs no filesystem.

- Number: 4096, name `ax_procinfo`. First native number; native numbers are appended, never reused.
- Signature: `long ax_procinfo(uint32_t after_pid, struct ax_procinfo *buf, uint64_t buf_bytes, uint64_t flags)`; arguments in rdi, rsi, rdx, r10.
- Iteration (cursor = last pid seen): the kernel writes records for all processes not yet reaped (zombies, state 3, are listed until their parent reaps them) with pid > `after_pid`, ascending pid order, as many whole records as fit in `buf_bytes`, and returns the record count. Start with `after_pid = 0`. Repeat with the pid of the last record until the return is 0. No snapshot guarantee across calls: a process may appear or vanish between calls; a pid is never repeated or reordered within one iteration.
- Record `struct ax_procinfo`, 80 bytes, fixed layout, 8-byte aligned. `size` is sizeof the record the kernel wrote; callers must advance by `size`, not by their own sizeof, so a later version can append fields. Fields: `u32 size, pid, ppid, uid, gid, state` (0 running, 1 sleeping, 2 stopped, 3 zombie), `u32 nthreads, pad`, `u64 start_ns` (since boot), `u64 utime_ns, stime_ns, rss_bytes`, `char comm[16]` (NUL terminated, truncated name).
- `flags`: must be 0 now. Non-zero returns `-AX_EINVAL` so that new flags can be added later.
- Errors: `-AX_EFAULT` if `buf..buf+buf_bytes` is not within the user address limit (checked first; nothing written) or if a fault occurs while copying (records already copied may remain in the buffer: a partial write, with -AX_EFAULT returned); `-AX_EINVAL` if `buf_bytes < sizeof(struct ax_procinfo)` or `flags != 0`; `-AX_ENOSYS` from a kernel that does not implement it (standard policy), so `ps` can fall back to procfs. No other errors; processes the caller may not see are silently skipped (visibility policy is open: initially all processes are visible to all users).
- Open questions: argv for `ps -f`; per-thread listing; a version without cursor semantics if pids can be reused.

## Data layouts
`kernel/include/ax/abi_types.h` defines the Linux x86-64 kernel ABI layouts used by the first syscalls: `ax_timespec`, `ax_timeval`, `ax_iovec`, `ax_stat` (144 bytes), `ax_utsname` (6x65), `ax_termios` (kernel layout, 36 bytes, NCCS 19) and `ax_winsize` with `AX_TCGETS`/`AX_TCSETS`/`AX_TIOCGWINSZ` etc., `ax_sigaction` (32 bytes, for `rt_sigaction`, sigsetsize 8), `ax_siginfo` (128 bytes, payload union not modelled), `ax_dirent64` (getdents64 records), `AX_AT_*` auxv types, and `AX_O_*`, `AX_PROT_*`, `AX_MAP_*`, `AX_AT_FDCWD`, `AX_WNOHANG`/`AX_WUNTRACED`. Note: `ax_termios` is the kernel's struct, not glibc's.

Verified by `userspace/tests/abi-check/layout-check.sh`: static asserts on sizeof, member offsets and member sizes (and constant values) against the host's Linux uapi headers; `--negative` mutates a copy of the header and requires the check to fail. Not verifiable on this host: `AX_NSIG` (64; the uapi `NSIG` is the legacy 32); `ax_dirent64` is compared with glibc's `struct dirent64` (no kernel uapi header exists); `ax_siginfo` is compared for size and the first three fields only; struct `ax_procinfo` (draft) has no Linux counterpart. HOST-TESTED only.

## reboot(2)
`reboot` (169) is in the subset so init can end a QEMU test run. Args: magic1, magic2, cmd, arg. Wrong magic1 or magic2 (`AX_REBOOT_MAGIC2`, `2A`, `2B`, `2C` accepted) returns -AX_EINVAL; the order is: the capability check first (Linux order), then magic1/magic2/cmd -> -AX_EINVAL. **EPERM is not implemented yet: main has no credentials; it is implemented when L07's perm/cred layer lands.** Until then a wrong magic or cmd returns -AX_EINVAL and there is no EPERM path. Implemented commands: `AX_REBOOT_CMD_POWER_OFF`, `_HALT`, `_RESTART`. All others (CAD_ON/OFF, RESTART2, SW_SUSPEND, KEXEC) return -AX_EINVAL. Constants are in `abi_types.h`, checked against `<linux/reboot.h>`.

## Rulings recorded from L05 (Archie's rulings via W14 test findings)
- `ax_procinfo` lists all processes not yet reaped, zombies included.
- `ax_procinfo` EFAULT: the range is checked against the user limit first; a fault while copying may leave a partial write, with -EFAULT returned. Same rule for other copy-out handlers.
- `writev`/`readv` iovec lengths: a single `iov_len` of 2^63 or more (negative when read as `ssize_t`) returns -AX_EINVAL (the first-iovec case, as Linux's `import_iovec` does); this is what W10's handlers do, probed by the host tests `writev_single_len_2p63_einval`, `writev_single_len_u64max_einval`, `writev_sum_overflow_first_iov_efault_not_einval` and `writev_huge_lengths_efault_no_overflow` (W10, branch agent/L05-W10-ioctl, not yet merged when this was written). A true overflow of the summed length cannot be reached: a huge first iovec fails the user-range check first with -AX_EFAULT. CORRECTION: an earlier version of this document recorded a deviation "total over INT64_MAX returns -EFAULT (Linux returns -EINVAL)"; that was wrong and is withdrawn (W10's code never did it). Whether Linux clamps the total transfer to its `MAX_RW_COUNT` is believed, unverified here; nothing in this ABI depends on it.
- Registering a syscall number twice returns -AX_EEXIST (W10's dispatcher).

## dev_t, mode bits, errno aliases
`AX_MKDEV/AX_MAJOR/AX_MINOR` use the glibc/musl 64-bit `dev_t` encoding (major: bits 8-19 and 32-63 above 12 bits; minor: bits 0-7 and bits 20-43). `AX_S_IF*` and permission bits are the Linux values. `AX_ENOTSUP` is an alias of `AX_EOPNOTSUPP` (95). Verified by `libc-check.c` (table of 110 major/minor pairs against glibc `makedev`/`major`/`minor`) and `layout-check.c` (S_* against `<linux/stat.h>`).

## Include rules
`syscall.h` includes nothing. `abi_types.h` includes only `<stdint.h>` (compiler header) and compiles with `-ffreestanding -nostdinc`. Both are idempotent and safe in any order with headers that repeat the same `AX_E*`, `AX_NAME_MAX` or `AX_PATH_MAX` `#define` with identical values (errnos are plain macros, not an enum). Checked by `include-compat-check.c` (simulated other header) and `freestanding-check.sh`.

## Added for interactive dash (W05 trace, agent/L05-W05 5380f04)
`rt_sigsuspend` (130) is needed: dash waits for SIGCHLD with it (seen in the interactive pty trace). `setrlimit` (160) is **from source grep, not observed in the trace**: it is not measured. It is kept because dash's `ulimit` builtin uses it per W05's source grep. The other 31 syscalls of the 32-call trace were already in the subset.

## Open flags and seek whence
`AX_O_*` now cover the full Linux x86-64 set used so far: RDONLY/WRONLY/RDWR/ACCMODE, CREAT, EXCL, NOCTTY, TRUNC, APPEND, NONBLOCK, DSYNC, DIRECT, DIRECTORY, NOFOLLOW, NOATIME, CLOEXEC, SYNC, PATH, TMPFILE (octal values as Linux; SYNC and TMPFILE are composites), plus `AX_SEEK_SET/CUR/END` 0/1/2. Every value is checked against the host (`layout-check.c` vs kernel uapi `fcntl.h`; `libc-check.c` vs glibc `<fcntl.h>` and `<unistd.h>`). `O_LARGEFILE` is intentionally not defined.

## tty and signal constants
`abi_types.h` also has the tty ioctl numbers (`AX_TCGETS`..`AX_TCSETSF`, `AX_TIOCSCTTY`, `AX_TIOCGPGRP`, `AX_TIOCSPGRP`, `AX_TIOCGWINSZ`, `AX_TIOCSWINSZ`, `AX_FIONREAD`, `AX_TIOCNOTTY`, `AX_TIOCGSID`), the kernel termios flag bits (`AX_ISIG`, `AX_ICANON`, `AX_ECHO*`, `AX_IXON`, `AX_OPOST`, `AX_ONLCR`, `AX_CS*`, `AX_B*` speed codes, ...), the `c_cc` indexes (`AX_VINTR`..`AX_VEOL2`), signal numbers `AX_SIGHUP`..`AX_SIGSYS` (1..31) with `AX_SIGRTMIN` 32 and `AX_SIGRTMAX` 64, `AX_SA_*` flags, `AX_SIG_BLOCK/UNBLOCK/SETMASK`, `AX_SIG_DFL/IGN/ERR`, and `struct ax_sigaction` (renamed from `ax_ksigaction`; 32 bytes, the raw kernel `rt_sigaction` layout).
Verification: `layout-check.c` compares every one with the kernel uapi headers (`asm/termbits.h`, `asm/ioctls.h`, `asm/signal.h`). `libc-check.c` also compares them with glibc, except: the `B*` speed codes (this glibc defines `B9600` as the number 9600, not the kernel code 015), `SA_RESTORER` (not in glibc userspace headers), and `SIGRTMIN` (glibc's is a runtime value, 34). `AX_SIGRTMAX` (64) cannot be compared with a header: the uapi `SIGRTMAX` is `_NSIG`, not exported; it is asserted equal to `AX_NSIG`.

## Kernel-internal restart codes (never user-visible)
`kernel/include/ax/errno_internal.h` defines `AX_ERESTARTSYS` 512, `AX_ERESTARTNOINTR` 513, `AX_ERESTARTNOHAND` 514, `AX_ERESTART_RESTARTBLOCK` 516 (Linux's kernel-internal numbers) and `AX_IS_ERESTART(r)`. They are NOT user errnos and NEVER reach user space. They sit below `AX_MAX_ERRNO` (4095), so `AX_IS_ERR()` treats them as ordinary errors; the syscall exit / signal delivery path must convert them before writing user rax: restart the call (rewind user rip over the `syscall` instruction) or return `-AX_EINTR`, per the code's meaning (see the header comments). The user-visible errno `AX_ERESTART` (85) is unrelated and unchanged.
The header is deliberately separate from `syscall.h` and `abi_types.h` (which userspace includes); a check fails if a restart code appears in either. `libc` and user programs must not include it.
`abi-check.py` verifies: four codes parsed; all above every host errno (host max 134); no collision with any AX_E* or host errno; all <= 4095; none appear in the user-visible headers. `errno-internal-check.c` static-asserts the values and `AX_IS_ERESTART`. Limit: these numbers are not in any uapi header, so they cannot be compared with the host; they are the Linux kernel-internal values from memory of include/linux/errno.h and are therefore NOT HOST-VERIFIED as values (only as non-colliding). `ENOIOCTLCMD` (515, Linux internal) is deliberately not defined; `AX_IS_ERESTART` excludes it.

## mount, umount2, statfs
`abi_types.h` adds `AX_MS_*` (mount flags: RDONLY, NOSUID, NODEV, NOEXEC, SYNCHRONOUS, REMOUNT, MANDLOCK, DIRSYNC, NOSYMFOLLOW, NOATIME, NODIRATIME, BIND, MOVE, REC, SILENT, RELATIME, STRICTATIME), `AX_MNT_FORCE/DETACH/EXPIRE` and `AX_UMOUNT_NOFOLLOW` (umount2), `AX_ST_*` (statvfs-style mount-state bits in `f_flags`) and `struct ax_statfs` (x86-64 `struct statfs`, 120 bytes: every word is a signed 64-bit long, `f_fsid` is two int32).
Do not mix `AX_MS_*` with `AX_ST_*`: they agree only for the low bits (ST_RELATIME is 4096, MS_BIND is 4096).
Verification: `AX_MS_*` are compared with the kernel uapi `<linux/mount.h>` (static asserts in `layout-check.c` and by name in `abi-check.py`) and with glibc `<sys/mount.h>` (`libc-check.c`). `struct ax_statfs` is compared with the kernel uapi `struct statfs` (`asm/statfs.h`) and glibc's (`<sys/statfs.h>`): size 120 and every field offset and size. NOT comparable with a kernel header: `AX_MNT_*`/`AX_UMOUNT_NOFOLLOW` and `AX_ST_*` (the kernel uapi has no such names on this host; they are verified against glibc only, `<sys/mount.h>` and `<bits/statvfs.h>`). `MS_VERBOSE` (alias of SILENT) and the kernel-internal MS_* above bit 21 (POSIXACL, PRIVATE, ...) are deliberately not defined.

## FAT attribute and inode-flag ioctls
`AX_FAT_IOCTL_GET_ATTRIBUTES` 0x80047210 (`_IOR('r',0x10,u32)`), `AX_FAT_IOCTL_SET_ATTRIBUTES` 0x40047211 (`_IOW('r',0x11,u32)`), with `AX_FAT_ATTR_RO/HIDDEN/SYS/VOLUME/DIR/ARCH` (0x01..0x20); the argument is a pointer to a `uint32_t`. `AX_FS_IOC_GETFLAGS` 0x80086601 (`_IOR('f',1,long)`) and `AX_FS_IOC_SETFLAGS` 0x40086602 (`_IOW('f',2,long)`); the argument is a pointer to an 8-byte `long`. `FS_IOC_FSGETXATTR` and `struct fsxattr` are NOT defined (add only if chattr/lsattr are in the tool set).
Verified: values compared with the kernel uapi `<linux/msdos_fs.h>` and `<linux/fs.h>` (where the host's `_IOR`/`_IOW` compute them) in `layout-check.c`, including that the size field encoded in each request equals the argument type; and recomputed independently from the asm-generic ioctl encoding in `abi-check.py`. Not in glibc headers, so these are verified against two sources (kernel uapi and the independent recomputation), not three.

## poll, select, rusage, timezone, clocks, getrandom, mmap flag
`abi_types.h` adds: `struct ax_pollfd` (8 bytes) with `AX_POLLIN/PRI/OUT/ERR/HUP/NVAL/RDNORM/RDBAND/WRNORM/WRBAND/RDHUP`; `AX_FD_SETSIZE` 1024 and `ax_fd_set` (128 bytes, 16 x u64); `struct ax_rusage` (144 bytes) with `AX_RUSAGE_SELF/CHILDREN/THREAD`; `struct ax_timezone` (8 bytes); `AX_CLOCK_REALTIME/MONOTONIC/PROCESS_CPUTIME_ID/THREAD_CPUTIME_ID/MONOTONIC_RAW/REALTIME_COARSE/MONOTONIC_COARSE/BOOTTIME`; `AX_GRND_NONBLOCK/RANDOM/INSECURE`; `AX_MAP_FIXED_NOREPLACE` 0x100000. `struct ax_itimerspec` is NOT defined (no timer syscalls yet). `AX_RUSAGE_BOTH` (-2, wait4 internal) is not defined.
Verified: kernel uapi headers (`asm/poll.h`, `linux/posix_types.h`, `linux/resource.h`, `linux/time.h`, `linux/random.h`, `asm-generic/mman-common.h`) in `layout-check.c` (sizes, field offsets and sizes, values), glibc (`poll.h`, `sys/select.h`, `sys/resource.h`, `sys/time.h`, `time.h`, `sys/random.h`, `sys/mman.h`) in `libc-check.c`, and by name against the header text in `abi-check.py`. Adding these types adds no syscall numbers: poll/select/getrusage/gettimeofday/clock_*/getrandom were already in the subset; `time`, `ppoll`, `pselect6`, `sysinfo`, `tkill`, `tgkill`, `waitid`, `msync`, `mlock`, `mincore` are not (a separate decision).

## madvise, mremap, msync
`AX_MADV_*` (NORMAL 0, RANDOM 1, SEQUENTIAL 2, WILLNEED 3, DONTNEED 4, FREE 8, REMOVE 9, DONTFORK 10, DOFORK 11, MERGEABLE 12, UNMERGEABLE 13, HUGEPAGE 14, NOHUGEPAGE 15, DONTDUMP 16, DODUMP 17, WIPEONFORK 18, KEEPONFORK 19). Newer advice (COLD, PAGEOUT, POPULATE_*, DONTNEED_LOCKED, COLLAPSE, GUARD_*) and the testing-only HWPOISON/SOFT_OFFLINE are NOT defined; an unknown advice value must return -AX_EINVAL. `AX_MREMAP_MAYMOVE` 1, `AX_MREMAP_FIXED` 2, `AX_MREMAP_DONTUNMAP` 4.
**Naming trap:** the msync flags are `AX_MSYNC_ASYNC` 1, `AX_MSYNC_INVALIDATE` 2, `AX_MSYNC_SYNC` 4, NOT `AX_MS_*`. `AX_MS_*` is the mount-flag prefix (`AX_MS_RDONLY` is also 1). The names `AX_MS_ASYNC/INVALIDATE/SYNC` do not exist, and `abi-check` and `layout-check` fail if they appear.
Verified against the kernel uapi (`asm-generic/mman-common.h`, `linux/mman.h`), glibc (`sys/mman.h`) and by name against the header text; negative controls per class, plus one for the prefix confusion.

## FIONBIO, FIOCLEX, FIONCLEX, termios2 (TCGETS2 family)
`AX_FIONBIO` 0x5421, `AX_FIONCLEX` 0x5450, `AX_FIOCLEX` 0x5451 (`AX_FIONREAD` 0x541B already existed). `struct ax_termios2` (44 bytes: `struct ax_termios` plus `c_ispeed`, `c_ospeed`) with `AX_TCGETS2` 0x802C542A (`_IOR('T',0x2A,termios2)`), `AX_TCSETS2` 0x402C542B, `AX_TCSETSW2` 0x402C542C, `AX_TCSETSF2` 0x402C542D; the size 0x2c is part of each request number.
Verified: FIONBIO/FIOCLEX/FIONCLEX against the kernel uapi `asm-generic/ioctls.h`, glibc `<sys/ioctl.h>` and by name. The TCGETS2 family and `ax_termios2` against the kernel uapi (`struct termios2`: size and every field offset and size; the request values, which the host header computes from `_IOR`/`_IOW`) and an independent recomputation in `abi-check.py`; NOT against glibc (glibc exposes the macros but leaves `struct termios2` incomplete), so those have two sources, not three.
Which of these a user program passes: dash on the host issued only `TIOCGPGRP` (0x540f) and `TIOCSPGRP` (0x5410), as raw values via strace of W05's static dash (HOST-TESTED, one interactive run: job control `sleep 1 &; kill %1; wait`); W05's earlier trace saw TCGETS2 from busybox, not dash. `TIOCSCTTY`, `TIOCGSID`, `TIOCNOTTY` were not issued by dash in that run, so they are verified against the headers only.

## tkill, tgkill (contract for the single-threaded first version)
`tkill` (200) and `tgkill` (234) are in the subset (Linux numbers, checked against the host `asm/unistd_64.h`; `gettid` 186 was already numbered). musl 1.2.6 uses them for `raise`, `abort` and `pthread_kill` (per L10's scan, not observed in W07's traces). No handlers exist yet: until W10/W11 add them they return -AX_ENOSYS.
Contract (from W11) for the first, single-threaded version:
- `tkill(tid, sig)`: `tid <= 0` or `sig` outside 0..64 -> -AX_EINVAL; no live process with `pid == tid` -> -AX_ESRCH; permission as for `kill` (caller uid equals target uid, or caller uid 0) else -AX_EPERM; `sig == 0` is an existence/permission probe and delivers nothing.
- `tgkill(tgid, tid, sig)`: `tgid <= 0` or `tid <= 0` -> -AX_EINVAL; -AX_ESRCH unless a live process has `pid == tid` and `tgid == tid`; then as `tkill`. Real thread ids (CLONE_THREAD) are a later phase.

## *at flags and d_type
`AX_AT_SYMLINK_NOFOLLOW` 0x100, `AX_AT_EACCESS` 0x200, `AX_AT_REMOVEDIR` 0x200, `AX_AT_SYMLINK_FOLLOW` 0x400, `AX_AT_NO_AUTOMOUNT` 0x800, `AX_AT_EMPTY_PATH` 0x1000 (`AX_AT_FDCWD` -100 already existed). EACCESS and REMOVEDIR share 0x200 on purpose (faccessat vs unlinkat). The auxv types `AX_AT_PHDR`.. share the `AX_AT_` prefix but are a separate value space. statx sync flags, `AT_RECURSIVE`, renameat2 and handle flags are NOT defined (no such syscall in the subset). W10's `#ifndef` fallbacks in `syscall_dispatch.h` for `AX_AT_SYMLINK_NOFOLLOW`, `AX_AT_NO_AUTOMOUNT` and `AX_AT_EMPTY_PATH` are now superseded: abi_types.h owns those three names.
`AX_DT_UNKNOWN` 0, `FIFO` 1, `CHR` 2, `DIR` 4, `BLK` 6, `REG` 8, `LNK` 10, `SOCK` 12, `WHT` 14. `struct ax_dirent64` offsets 0/8/16/18/19 are asserted as literals as well as against glibc.
Verified: AT_* against `linux/fcntl.h` (kernel uapi text, by name) and glibc `<fcntl.h>`; DT_* against glibc `<dirent.h>` (no kernel uapi header defines them, so two sources: glibc compile and the text parse); dirent layout against glibc plus literals.

## getdents (78): permanently ENOSYS by policy
`getdents` (78) stays numbered (reserved, so the number is never reused for something else) but is **permanently -AX_ENOSYS by policy**: musl uses `getdents64` (217) only, and no `struct linux_dirent` (the old 32-bit-offset record) is defined. Use `struct ax_dirent64`.

## futex, arch_prctl, flock, sigaltstack, rlimit, and the T014 test-wave constants
Numbered in the subset (so these constants apply): `futex` 202, `arch_prctl` 158, `flock` 73, `sigaltstack` 131, `getrlimit` 97, `setrlimit` 160, `prlimit64` 302, `times` 100, `clone` 56, `fcntl` 72, `access` 21, `wait4` 61, `clock_nanosleep` 230. Handlers are W10's business; the constants do not promise an implementation.
- `AX_FUTEX_WAIT` 0, `WAKE` 1, `PRIVATE_FLAG` 128, `CLOCK_REALTIME` 256. Nothing else (REQUEUE, PI, BITSET, WAKE_OP) is defined.
- `AX_ARCH_SET_GS` 0x1001, `SET_FS` 0x1002, `GET_FS` 0x1003, `GET_GS` 0x1004.
- `AX_LOCK_SH` 1, `EX` 2, `NB` 4, `UN` 8.
- `AX_SS_ONSTACK` 1, `AX_SS_DISABLE` 2, `AX_MINSIGSTKSZ` 2048 (the kernel uapi value; glibc 2.42 turns `MINSIGSTKSZ` into a runtime `sysconf` value, so do not compare the two), `struct ax_stack_t` (24 bytes, offsets 0/8/16, padding member `ss_pad`).
- `AX_RLIMIT_*`: all 16 x86-64 numbers (CPU 0 .. RTTIME 15), `AX_RLIM_NLIMITS` 16, `AX_RLIM_INFINITY` `~0ULL`, `struct ax_rlimit` (16 bytes, `rlim_cur`, `rlim_max`; the same layout serves prlimit64).
- `AX_TIMER_ABSTIME` 1; `AX_MAP_GROWSDOWN` 0x100, `NORESERVE` 0x4000, `POPULATE` 0x8000, `STACK` 0x20000; `AX_F_DUPFD` 0, `GETFD` 1, `SETFD` 2, `GETFL` 3, `SETFL` 4, `F_DUPFD_CLOEXEC` 1030, `AX_FD_CLOEXEC` 1; `AX_F_OK` 0, `R_OK` 4, `W_OK` 2, `X_OK` 1.
- `AX_CLONE_VM` 0x100, `FS` 0x200, `FILES` 0x400, `SIGHAND` 0x800, `THREAD` 0x10000, `SETTLS` 0x80000, `PARENT_SETTID` 0x100000, `CHILD_CLEARTID` 0x200000, `CHILD_SETTID` 0x1000000. Values only: which combinations clone accepts is the handler's decision (the first version is single-threaded, see tkill).
- `AX_WIFEXITED`, `WEXITSTATUS`, `WIFSIGNALED`, `WTERMSIG`, `WIFSTOPPED`, `WSTOPSIG`, `WCOREDUMP`: function-like macros over the wait4 status word (arguments evaluated more than once); `struct ax_tms` (32 bytes, four int64 clock ticks).
Verification sources: kernel uapi text and compile for all of futex, arch_prctl, sigaltstack (`SS_*`, `MINSIGSTKSZ`), rlimit, clone, tms, MAP_*, F_*, TIMER_ABSTIME. glibc is a second source for flock, `SS_*`, rlimit (the numbers, `RLIM_INFINITY`, struct layout), MAP_*, F_*, `*_OK`, `TIMER_ABSTIME` and `tms`; the wait macros are compared with glibc over all 65536 16-bit status values. ONE SOURCE ONLY (kernel uapi, no glibc counterpart): `FUTEX_*`, `ARCH_*`, `CLONE_*` (glibc exposes them only under `_GNU_SOURCE <sched.h>`), `MINSIGSTKSZ`. ONE SOURCE ONLY (glibc, no kernel uapi counterpart): `R_OK`/`W_OK`/`X_OK`/`F_OK` and the `AX_W*` status macros.
