<!-- SPDX-License-Identifier: MIT -->
# Linux syscall compatibility: policy and plan (T014)

Status: PLAN, draft by L10-W09. It proposes policy; nothing here is a decision until Archie/JJ confirm.
Nothing in this document was run in QEMU. Facts about musl come from a scripted scan of the musl 1.2.6 source (evidence HOST-TOOL, method in section 8). T1/T2 come from a scripted scan of the toybox 0.8.12 source (HOST-TOOL, section 8) whose tarball provenance is trust-on-first-use. Development-tool needs are still unmeasured (marked UNVERIFIED).
Reconciled 2026-11-28 against main cc7178f8: `AX_LINUX_SYSCALLS` now has 109 entries (4 added since the first draft: `tkill`, `tgkill`, `rt_sigsuspend`, `setrlimit`), `docs/SYSCALL-INVENTORY.md` (W08, HOST-TESTED under strace) and the L05 rulings in `docs/SYSCALL-ABI.md`.
ABI files (`docs/SYSCALL-ABI.md`, `kernel/include/ax/syscall.h`, `abi_types.h`) are owned by L05 and are only quoted here.

## 1. What "Linux compatible" means

Compatibility is per syscall (and per flag/behaviour of that syscall), at the x86-64 Linux ABI: same numbers, register convention, errno values, struct layouts. Each syscall in `AX_LINUX_SYSCALLS` is assigned exactly one class:

| Class | Meaning |
|---|---|
| EXACT | Same results and errors as Linux for every input the tests cover. |
| PARTIAL | Works for a documented subset of flags/arguments. Everything outside the subset fails with a documented errno (normally EINVAL or ENOSYS-like EOPNOTSUPP), never silently succeeds. |
| DEVIATION | Deliberately behaves differently from Linux, recorded in the table below with who ruled it. Callers must not depend on either behaviour. |
| UNSUPPORTED | Not implemented. Returns -ENOSYS (section 4). |

Pure subset membership is not a claim of compatibility: a listed-but-unimplemented entry is UNSUPPORTED (`docs/SYSCALL-ABI.md`, ENOSYS policy).

### Known deviations (register)

| # | Syscall | Linux | Axiovarn | Ruled by | Source |
|---|---|---|---|---|---|
| D1 | `getdents` (78) | implemented (old 32-bit-offset `linux_dirent` records) | permanently `-ENOSYS`; use `getdents64` (217) | L05 (POLICY-DIFFERS) | `docs/SYSCALL-ABI.md`, "getdents (78): permanently ENOSYS by policy" |

Withdrawn: an earlier version of this document listed `writev` with a total length over INT64_MAX returning -EFAULT instead of -EINVAL as D1. L05 withdrew it (that was never what the handlers did): a single `iov_len` of 2^63 or more returns -EINVAL as on Linux, so there is no `writev`/`readv` deviation.
Subset entries whose behaviour is order-dependent are PARTIAL until the missing piece lands, for example `reboot` (169): capability check first (EPERM), then magic/cmd (EINVAL); EPERM is not implemented yet because main has no credentials, so a wrong magic or cmd returns EINVAL with no EPERM path.

Rules for the register: a deviation needs an owner's ruling, a one-line reason, and a test that asserts the Axiovarn behaviour (class DEVIATION, section 3). D1 is a policy difference: the test asserts `-ENOSYS` and must keep passing even if the syscall table later gains handlers for neighbouring numbers. Tests must accept the documented Axiovarn result only; "either result is fine" is for callers, not for the test.

## 2. Tiers

A tier is a set of programs that must run. A syscall "needed" by a tier must be at least PARTIAL for the flags that tier uses. Lower tiers are included in higher ones.

### T0: musl startup and a shell
Goal: a static musl binary starts, prints, exits; an interactive shell (T010) runs commands.

Derived from musl 1.2.6 x86-64 (HOST-TOOL): `__libc_start_main` calls `poll` only when the process is set-id or `AT_SECURE` is set (a descriptor sanity check; an ordinary start does not issue it), `__init_tls` calls `set_tid_address` and `arch_prctl` (set_thread_area), malloc uses `mmap`/`munmap`/`brk`/`mprotect`/`madvise`, stdio uses `read`/`write`/`writev`/`close`/`lseek`, stdout also issues `ioctl(TIOCGWINSZ)`, exit uses `exit_group`. Signals: `rt_sigaction`, `rt_sigprocmask`, `rt_sigreturn`, `sigaltstack`. Shell job control and exec: `fork`/`vfork`/`clone`, `execve`, `wait4`, `kill`, `pipe`/`pipe2`, `dup`/`dup2`/`dup3`, `fcntl`, `chdir`/`getcwd`, `getpid`/`getppid`, `setpgid`/`getpgid`/`setsid`, `umask`, `ioctl` (TCGETS/TCSETS/TIOCGWINSZ, process-group ioctls to be confirmed with L05), `open`/`openat`, `fstat`/`newfstatat`, `getdents64`, `readlink`, `access`/`faccessat`, `uname`, `clock_gettime`, `nanosleep`, `futex`, `set_robust_list`, `getrandom`.

Result of checking this list against the current subset (HOST-TOOL, section 8): all of it is in `AX_LINUX_SYSCALLS` at main cc7178f8. The first draft found `tkill` (200) missing (musl uses it for `raise()`, `abort()`, `pthread_kill()`); L05 has since added `tkill` and `tgkill` (234). They are numbered but have no handler yet, so they still return -ENOSYS until W10/W11 add them (`docs/SYSCALL-ABI.md`, "tkill, tgkill").

Measured on the first image (docs/SYSCALL-INVENTORY.md, W08, HOST-TESTED under strace, not QEMU): the musl test binaries `hello`, `stdio`, `string`, `malloc_free`, `argv_env`, `errno_test`, `stdio_with_file` and `axv-run-tests` use 19 syscalls in union (`arch_prctl brk close dup2 execve exit_group fork ioctl mmap munmap open pipe read rt_sigprocmask set_tid_address unlink wait4 write writev`); `hello` alone uses 7 (`arch_prctl execve exit_group ioctl set_tid_address write writev`). The toybox build (`ls cat echo mkdir`, traced by W06, not re-traced by W08) uses 24. W08 reports none of them missing from the subset. This agrees with the T0 list above: the inventory is a subset of it, and T0 remains the wider target (the shell, signals, job control).
musl does not need `statx` on x86-64 (`fstatat.c` only tries it where `time_t` is wider than the kernel's stat time field; here it calls `newfstatat` directly).

### T1: toybox 0.8.12 default-enabled commands
Note: this is the default-y toybox set, not the shipped first image (which has only `ls`, `cat`, `echo`, `mkdir` and `axps`, per L05).
Measured (HOST-TOOL, static scan, section 8): 185 commands have `default y` in toybox 0.8.12. Syscalls those commands can reach that are NOT in the current subset, with the number of T1 commands that call them directly (examples in brackets). This is a reachability upper bound from source, not a trace.

| Count | Syscalls (not in subset) |
|---|---|
| 6 | `mknodat` (mkfifo, mknod, cp, tar) |
| 5 | `fchownat` (chgrp, cp, tar), `utimensat` (touch, cp, gzip, tar) |
| 4 | `linkat` (ln, link), `symlinkat` (ln, cp), `sync` (sync, reboot), `sysinfo` (free, uptime, ps, dmesg), `syslog` (dmesg, logger) |
| 3 | `mount` (mount, umount), `ppoll` (inotifyd, microcom), `setsockopt` |
| 2 | `chroot`, `clock_settime`, `fdatasync`, `getsockname`, `recvfrom`, `setitimer`, `setpriority` (nice, renice), `statfs` (stat) |
| 1 | `accept`, `adjtimex`, `delete_module`, `fallocate`, `finit_module`, `init_module`, `getpeername`, `getpriority`, `inotify_add_watch`, `inotify_init1`, `ioprio_get`, `ioprio_set`, `listen`, `mlock` (memeater), `mlockall`, `pause`, `personality`, `pivot_root`, `readahead`, `recvmsg` (ping), `sched_*` get/set scheduler, param, affinity, attr, priority range (chrt, taskset, uclampset), `sendto`, `sethostname`, `setns`, `settimeofday`, `socket` (ping), `swapon`, `swapoff`, `umount2`, `unshare` |

Reachable only through shared helpers in toybox `lib/`, no T1 command calls them directly: `bind`, `connect`, `shutdown`, `copy_file_range`, `renameat2`, `timer_create`, `timer_settime`, xattr calls (`getxattr` family).
T1 reaches 135 distinct syscalls in total, 74 not in the subset (57 directly, 17 only through `lib/`); the other 61 are already in the subset. Not measured by this scan: flag-level behaviour (which `open`/`fcntl`/`ioctl` request values are used).
The T1 core that matters for a usable system is the filesystem group (`mknodat`, `fchownat`, `utimensat`, `linkat`, `symlinkat`, `sync`, `fdatasync`, `statfs`) because `cp`, `ln`, `touch`, `tar`, `mkfifo` and `stat` depend on it. Networking, module, mount, swap, scheduler and namespace calls belong to specialised commands and can be UNSUPPORTED without breaking the basic tools.

### T2: toybox non-default and pending commands, then dev tools
Measured (HOST-TOOL): only 3 commands outside `toys/pending` are not `default y`, and they add no syscall beyond T1. The 52 commands in `toys/pending` (unfinished toybox code) add: sockets (`sendto`, `recvfrom`, `setsockopt`, `bind`, `socket`, `accept`, `listen`, `getsockname`, `connect`, `getpeername`), `syslog`, `tkill` (strace, more, syslogd, bootchartd, tcpsvd; now numbered, no handler yet), `pselect6`, `ppoll`, `setitimer`, `ptrace` and `rseq` (strace), `rt_sigsuspend` (tcpsvd; now numbered), `munlock`, plus T1 ones above. Pending commands are informational, not a requirement.
Development tools (compiler, make, git) are NOT measured: no source for them exists on this host. Expected needs, UNVERIFIED: threads (`clone` thread flags, `futex`, `tgkill`/`tkill`), file `mmap`/`msync`, `epoll`/`eventfd`/`timerfd`/`signalfd`, AF_UNIX sockets, `memfd_create`, `statx`.

### T3: everything else
No list. Anything not above is UNSUPPORTED until a task adds it. Compatibility with a specific application is established only by running it, never inferred from tier membership.

## 3. Test classification and what counts as a pass

Every test case targets one (syscall, behaviour) pair and declares one class in its name or header comment. Pass criteria:

| Class | Pass means | Where it can run |
|---|---|---|
| ORACLE | Result matches real Linux for the same inputs. Expected value is captured from the host (evidence HOST-ORACLE) or a recorded table generated by a host run. Used for EXACT syscalls. | Expected values generated on host; the test itself runs in QEMU. |
| SPEC | Result matches the written spec in `docs/SYSCALL-ABI.md` where Linux has no stable answer (e.g. `ax_procinfo`, native numbers). | QEMU. |
| DEVIATION | Result matches the documented Axiovarn behaviour from the register (D1...) and is not the Linux one. | QEMU. |
| PARTIAL-IN | An in-subset input behaves as documented. | QEMU. |
| PARTIAL-OUT | An out-of-subset input fails with the documented errno, with no side effect. | QEMU. |
| ENOSYS | An unimplemented/reserved number returns exactly `-ENOSYS` (-38), no signal, no kill (section 4). | QEMU. |
| LAYOUT | Struct sizes/offsets/constants match uapi (existing `userspace/tests/abi-check`). | Host (HOST-TOOL). |

A case is PASS only if it ran and its check held. States reported: PASS, FAIL, SKIP (precondition not met, with reason), MISSING (the syscall returned ENOSYS and the case is not in the ENOSYS class). MISSING is not PASS and not hidden: it is listed in the summary as a gap. Host-only runs (HOST-ORACLE, HOST-MODEL, HOST-TOOL) must never be reported as QEMU results. No test may core-dump the test process. A test must not pass by hardcoding the expected return of the syscall under test.

## 4. ENOSYS handling and reporting

Per `docs/SYSCALL-ABI.md`: any number not in the implemented table returns `-ENOSYS`; no signal, no kill; the kernel logs once per number at debug level, rate limited. Additional proposals (not yet agreed with L05):
- The test runner treats an unexpected `-ENOSYS` as MISSING and prints one serial line per syscall, for example `COMPAT MISSING nr=200 name=tkill case=raise_abort`, so a run produces a list of gaps rather than a single failure.
- The kernel's once-per-number log line should include the number, the caller's pid and the comm name so a QEMU serial log alone is enough to find the caller.
- The gap list from a run is the input to the next claim of syscalls: a number is added only when a tier needs it (section 5).
- Fallback behaviour is the library's job (musl falls back on ENOSYS); the kernel never emulates a missing syscall by guessing.

## 5. Adding a syscall to the subset

All steps in one change, reviewed by L05 (owner of the ABI files); this worker does not edit those files.
1. Decide the class (EXACT/PARTIAL/DEVIATION) and the tier that needs it. State both in the change description.
2. Add `X(name, nr)` to `AX_LINUX_SYSCALLS` in `kernel/include/ax/syscall.h` with the Linux x86-64 number. The number must not be reused or repurposed. Any struct it needs goes into `abi_types.h`.
3. Run `python3 userspace/tests/abi-check/abi-check.py` (number check against the host's `asm/unistd_64.h`) and `layout-check.sh` for new layouts.
4. Add tests under `userspace/tests/syscall-compat/`: at least one success case, the main error cases, and for PARTIAL the out-of-subset case. Each declares its class (section 3).
5. Implement the handler through the dispatcher (W10, `docs/SYSCALL-KERNEL.md`); the dispatcher registration is the point at which the syscall stops being UNSUPPORTED.
6. Regenerate the syscall inventory with W08's tool `userspace/tests/syscall-inventory`, which writes `docs/SYSCALL-INVENTORY.md`. That file lists the syscalls observed in host strace runs of the test and toybox binaries and flags any not in the subset; it does not record class or implemented state, so those stay in the register and in the test results.
7. Any deviation from Linux goes into the register in section 1 and into `docs/SYSCALL-ABI.md` rulings, with the owner who ruled it.

## 6. Open questions for L05 (to be relayed)
- Q1 (resolved): `tkill`/`tgkill` were missing from the subset; L05 added both. Remaining: they return -ENOSYS until handlers land (W10/W11). Tests keep reporting them as MISSING until then.
- Q2: `docs/SYSCALL-ABI.md` records that dash on the host issued only TIOCGPGRP/TIOCSPGRP; are those, plus TCGETS/TCSETS/TIOCGWINSZ, the whole T0 ioctl set? Which errno for an unknown request: ENOTTY (Linux for non-tty fds) or EINVAL/ENOSYS?
- Q3: Does the dispatcher log once per number as in the ABI doc, and may the log line carry pid and comm?
- Q4: Is "PARTIAL out-of-subset returns EINVAL" acceptable as the general rule, or should some (e.g. unknown `clone` flags, `mmap` flags) return EOPNOTSUPP/ENOSYS?
- Q5 (resolved): the writev deviation was withdrawn by L05. Open: when `preadv`/`pwritev` are added, should they follow the same -EINVAL rule for `iov_len` of 2^63 or more?
- Q6: Which statfs/uname/`/proc` facts do T1 tools need before procfs exists: keep `ax_procinfo` (4096) as the only `ps` path?

### L05's ranking of subset additions (answer to Q7, relayed by L10; Archie/JJ can override; nothing is numbered until the T025 round)
The first userspace image ships toybox with only `ls`, `cat`, `echo`, `mkdir` plus Axiovarn's own `axps`, not the 185 default-y commands. So `cp`, `ln`, `touch`, `tar`, `mkfifo` and `stat` are not in the first image, and the filesystem group does not rank with the first group. Order:
1. What blocks `dash -i` and `abort()`: `tkill` and `tgkill`, then the T025 chain: `setpgid`/`getpgid`/`kill`/`rt_sigsuspend` (already numbered on L05's stack), `wait4` WSTOPPED, `ioctl` TIOCGPGRP/TIOCSPGRP, `getdents64`, `getcwd`, `chdir`.
2. The filesystem group, when someone adds `cp`/`touch`/`ln` to the image: `utimensat`, `fchownat`, `linkat`, `symlinkat`, `mknodat`, `statfs`, `sync`/`fdatasync`, with L07's backends first. A number without a backend is ENOSYS, which our tests keep recording as MISSING.
3. `ppoll`, `sysinfo`, `waitid`, `msync`, `mlock`.
This supersedes the earlier ranking (tgkill/waitid, ppoll, msync/mlock, time/sysinfo/pselect6) and answers Q7. The measured T1 list (HOST-TOOL, this document) is the default-y toybox set, not the shipped image; it shows what would be needed if more commands were added, not what the first image needs. The tier labels T0/T1 are unchanged. T0 matches the first image more closely than T1 does.

## 7. Open items outside L05
- Independent check of the toybox tarball hash against a trusted reference is still open with L05 (section 8).
- Dev tools (T2) are unmeasured; no source on this host.
- W08's category table is not yet delivered; tier lists should be reconciled against it when it exists.

## 8. Method (HOST-TOOL) and provenance
Scratch files are under `~/.cache/axiovarn/L10-W09`. Nothing was built or run from the toybox source.

musl (T0): syscalls musl references: `rg -o '\bSYS_[a-z0-9_]+'` over `src`, `ldso`, `crt` and `arch/x86_64` of `~/.cache/axiovarn/L05-W04/musl-1.2.6` (341 names, including 32-bit and time32/time64 variants), filtered to drop `*32`, `*64`, `_time32/_time64`, `mmap2`, `socketcall` and non-x86 entries, then compared with the 105 `X()` entries of `AX_LINUX_SYSCALLS` as of the first draft; re-run against main cc7178f8's 109 entries: 102 of the 109 are referenced by musl, and `tkill`, `tgkill`, `poll`, `set_tid_address` and `arch_prctl` are all present using `comm`. First-draft result: 99 of the 105 subset entries were referenced; not referenced: `creat`, `getdents64`, `getpgrp`, `pread64`, `prlimit64`, `pwrite64` (artefact of the `*64` filter, not a finding). T0 names were then checked one by one; only `tkill` was missing. The musl tarball hash was not checked by this worker.

toybox (T1/T2): `userspace/tests/syscall-compat/scan-toybox.py TOYBOX_SRC kernel/include/ax/syscall.h` (committed; `python3 -I userspace/tests/syscall-compat/scan-toybox.py --self-test` runs 8 checks against a built-in fixture, HOST-TOOL, usage is in the script header). It strips comments and strings, finds calls to libc functions in each command's `.c` file, maps each libc function to the x86-64 syscalls musl would issue with a table inside the script, adds explicit `syscall(SYS_x` / `__NR_x` uses, and diffs against the subset. T1 = config blocks with `default y`; T2 = other commands outside `toys/pending`; pending reported separately; `toys/android` and `toys/example` skipped. Limits: static name matching (a local function sharing a libc name, or a function pointer, can mislead), the mapping table is hand-written, and shared `lib/` helpers are reported separately as "lib-only" because their callers are not traced. Not a trace: it shows what a command can reach, not what it does at run time, and says nothing about flags.

toybox provenance (as told by L05 via L10): toybox 0.8.12 tarball sha256 `ad88a921133ae2231d9f2df875ec0bd42af4429145caea7d7db9e02208a6fd2e`, 3,600,320 bytes, pinned by L05 in `userspace/tools/toybox.pin` (branch `agent/L05-W06-merge`). Trust on first use: downloaded from landley.net by L05-W07, hash computed after the download; no signature or independent checksum was compared by anyone. This worker checked with `sha256sum` and `stat` that its copy (`~/.cache/axiovarn/L10-W09/toybox-0.8.12.tar.gz`, copied from L05-W06) has exactly that sha256 and size, and that the copies in L05-W06, L05-W07 and L05-W05 have the same sha256. That proves the copies are identical to the pin, not that the pin is the genuine upstream release. The measured T1/T2 lists are therefore HOST-TOOL results over a tarball of unverified provenance. The independent trusted-reference check is open with L05.
