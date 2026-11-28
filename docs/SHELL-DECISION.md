<!-- SPDX-License-Identifier: MIT -->
# First shell decision (T010, L05-W05)

**Recommendation: dash 0.5.12, built static against musl.** Bash and Zsh come later per ROADMAP/ARCHITECTURE.

## Measured results (added after Q93 approval) - HOST-TESTED, not QEMU-tested
Built by `userspace/shell/build.sh` with clang against the musl 1.2.6 sysroot (libc.a sha256 7eac7bd5...4f8b), static, `-Os`, stripped.
- Binary `build/userspace/shell/sh` (identical copy `dash`): 182,976 bytes, sha256 `4f26be5c581c8c5e439c93b1dccc51936f33ecca225688720ac647e574c5abcc`, statically linked, no dynamic section. (The hash is for this exact toolchain/host run; reproducibility across hosts not checked.)
- Host test `userspace/shell/test-host.sh`: 16/16 AXV-TEST PASS (echo, arithmetic, cmdsub, for, case, pipe, exit codes, cd, trap EXIT, ||, kill -l, RT signal names, heredoc, subshell). Not a conformance suite.
- Syscalls from `strace -f -ff` of a script with redirects, a pipe, a failing external, `$?`, a subshell `exit 2` and `exit 7` (only pre-exec calls of children counted), 23: arch_prctl brk close dup2 execve exit_group fcntl fork geteuid getpid getppid mmap munmap open pipe rt_sigaction rt_sigprocmask rt_sigreturn set_tid_address stat vfork wait4 write. A broader run adds chdir and read. This is far smaller than my source-grep estimate: no ioctl/getdents64/getrlimit in these runs, because job control is off for `-c`. Interactive mode and globbing were not traced, so expect ioctl, getdents64 and tcsetpgrp there.
- Bug found and fixed by testing: my first `signames.c` left RT signals (32-64) NULL, so `kill -l` segfaulted. Now named RT32..RT64 (differs from real dash, which prints RTMIN+n; harmless).
- License check: `mksignames` was never compiled or run (not in make.log; `signames.o` built from our `signames.c`); no GPL/Bash strings in the binary. The tarball still contains `mksignames.c` (GPL, unused). Ship `userspace/shell/COPYING.dash` (BSD-3 notices) with the binary.
- Build quirk: dash's tarball has no config.sub, so cross detection relies on literal `--build/--host` triplets (configure.log: "cross compiling... yes", build compiler `cc`).

## Interactive and globbing syscall trace (HOST-TESTED, pty, `strace -f -ff`)
Driver: python pty running `strace -f -ff ... sh -i`, typing: echo, `cd /usr; pwd`, `echo /us*` (glob), a redirect, a background job (`busybox sleep 30 &`), `jobs`, `kill %1; wait`, `(exit 3); echo $?`, a pipeline, `exit`. Children counted up to their exec. 32 syscalls: arch_prctl brk chdir close dup2 execve exit_group fcntl fork getcwd getdents64 geteuid getpgid getpid getppid ioctl kill mmap munmap open pipe read rt_sigaction rt_sigprocmask rt_sigreturn rt_sigsuspend set_tid_address setpgid stat vfork wait4 write.
Newly needed beyond the `-c` set (23): **ioctl, getdents64, getcwd, setpgid, getpgid, kill (incl. negative pid = process group), rt_sigsuspend, chdir, read**.
Specifics for W10/L07 (what the kernel must really implement, not stub):
- `fcntl(F_DUPFD, 10)` + `F_SETFD FD_CLOEXEC`: dash moves its tty fd to fd >= 10 (F_DUPFD must honour the minimum fd).
- `ioctl(fd, TIOCGPGRP)` and `ioctl(fd, TIOCSPGRP)` on the controlling tty (job control; dash calls TIOCSPGRP on every foreground job switch). There is no `tcsetpgrp` syscall: musl's tcsetpgrp is this ioctl. The trace did not show dash itself issuing a TCGETS-family ioctl (isatty), but it is expected for non-tty detection elsewhere (e.g. busybox showed TCGETS2); return ENOTTY, not ENOSYS, for non-ttys. (Not observed from dash, so unverified.)
- `setpgid(0, pgid)` and `getpgid`, `kill(-pgid, sig)` (job kill), `rt_sigsuspend` (dash waits for SIGCHLD with it), `wait4(-1, ..., WSTOPPED)` (job control flag).
- `getdents64` on a directory fd for glob (`echo /us*` opens the dir via open + getdents64), `getcwd`, `chdir`.
- Startup does `open("/dev/tty", O_RDWR)` (observed) when interactive; without a tty dash runs non-interactively, so a kernel with no ttys yet can still use `sh -c` and scripts (the 23-call set).
Not traced: line editing (dash has none without libedit), history, `ulimit`, `times`, tilde expansion of `~user` (musl getpwnam reads /etc/passwd: open/read/close only).

## patches/
`userspace/shell/patches/` is intentionally empty (see its README): dash builds unpatched; the only changes are the original `signames.c` and the Makefile.in rule removal, both done inside `build.sh`.

## Evidence status of the original comparison (written before any build)
- **HOST-TESTED:** source inspection only (downloaded tarballs in a scratch dir, extracted, read, grepped). Host `/usr/bin/busybox` binary inspected.
- **NOT TESTED / NOT MEASURED:** I did **not** build any shell or musl. My attempt to build musl from source was refused by the session's permission classifier, so there are no binary sizes for dash, toybox or a busybox-ash-only build, and no strace syscall counts. No QEMU testing (no syscall layer/ELF loader yet, T008). Size figures below are labelled either "measured" (the one host binary) or "source size".
- Source checksums (sha256), so W06 can pin the same files:
  - dash-0.5.12.tar.gz `6a474ac46e8b0b32916c4c60df694c82058d3297d8b385b74508030ca4a8f28a`
  - toybox-0.8.12.tar.gz `ad88a921133ae2231d9f2df875ec0bd42af4429145caea7d7db9e02208a6fd2e`
  - busybox-1.36.1.tar.bz2 `b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314`
  - musl-1.2.5.tar.gz `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`
  (Checksums are of what I downloaded; they are not compared against upstream-published values. W02/W04 should verify against upstream.)

## Comparison

| | dash 0.5.12 | busybox ash 1.36.1 | toybox sh 0.8.12 | tiny original shell |
|---|---|---|---|---|
| License | BSD-3-clause (COPYING: Berkeley/Almquist/Herbert Xu) | **GPL-2.0-only** (its LICENSE says v2 only, "or later" not allowed) | 0BSD | ours (choose) |
| GPLv3/LGPLv3 plan fit | fine, permissive | **Risky**: GPLv2-only cannot be combined into GPLv3 works. Fine as a separate program, but needs L05/W04/JJ sign-off | fine | fine |
| Size | source: 15.8k lines C in src/ (measured by `wc -l`). No binary measured | host busybox (all 392 applets, static, stripped) = 1,300,408 bytes measured; ash-only not measured | source: toys/pending/sh.c 4.8k lines; binary not measured | n/a |
| POSIX conformance | Designed as a POSIX sh (NetBSD ash lineage); the Debian/Ubuntu /bin/sh. Not run through a conformance suite by me | ash, broadly POSIX, plus bash extensions | **Incomplete**: lives in `toys/pending/`, `default n`, own header TODO lists `case`, `$(( ))` and job control missing | whatever we write; months of work to be reliable |
| Build with musl | Plain autotools/C. Needs fork/pipe/etc, nothing glibc-specific that I found. Not built | Known to build on musl (Alpine ships it), but Kconfig-driven, more fiddly. Not built by me | Builds with musl upstream-supported, but sh is pending | we control it |
| Interactive niceties | Minimal (no history/completion unless libedit; off by default) | History/line edit available | n/a | n/a |

## Syscall surface (dash), from source grep, not strace
libc calls dash makes in src/*.c: open/close/read/write, dup2, fcntl, pipe, fork (and vfork in jobs.c), execve, wait3, kill, getpid/getppid, uid/gid getters, getcwd/chdir, umask, getrlimit/setrlimit, sigaction/sigprocmask/sigsuspend, setpgid/tcsetpgrp/tcgetpgrp/getpgrp, isatty, opendir/readdir (via `glob`), fnmatch (pure), getpwnam (`~user`), time, getenv.
Expected Linux syscalls through musl (to be confirmed by W09 strace on a built binary): read, write, open/openat, close, dup2/dup3, fcntl, pipe/pipe2, clone (fork/vfork), execve, wait4 (wait3), kill, getpid, getppid, getuid/geteuid/getgid/getegid, getcwd, chdir, umask, getrlimit, setrlimit, rt_sigaction, rt_sigprocmask, rt_sigsuspend, setpgid, getpgrp, ioctl (TIOCGPGRP/TIOCSPGRP/TCGETS via isatty & tcsetpgrp), getdents64, stat/fstat/lstat, lseek, brk/mmap (malloc), exit_group.
Implication: this matches W10's planned first handler set (write, exit, brk/mmap, read, open/close, execve, fork/clone, wait4) plus dup2, pipe, fcntl, sigaction/sigprocmask, getdents64, stat, getcwd/chdir and basic ioctl. Job control (setpgid, tcsetpgrp, ioctl, sigsuspend) can be stubbed with ENOSYS/ENOTTY initially; `sh -c` and script running do not need it, though dash interactive startup probes it. Verify.

## Why dash
1. Only candidate that is both a finished POSIX shell and permissively licensed with no GPLv2-only problem.
2. Small, dependency-free C; simple to cross-build static with musl.
3. toybox sh is explicitly unfinished; busybox ash drags in GPLv2-only; a new shell delays the first-shell milestone for no gain.
4. Role is `/bin/sh` for init scripts. Bash/Zsh follow later.

## Risks / caveats
- Sizes and syscall list are unmeasured; W06/W09 results supersede this doc. If dash fails to build/run on the minimal layer, fallback is busybox ash.
- dash has no interactive editing; fine for first boot, not the end-user shell.
- Build-time note: dash generates sources (mkinit, mknodes, mksyntax, mksignames) with host tools; a clean cross build must handle that (W03/W06).

## Open questions for L05
- Please relay to Archie/JJ: GPLv2-only busybox licensing vs GPLv3 kernel (W04 owns the audit).
- Permission note: building downloaded source (musl) was blocked for me in this session; if L05 wants measured sizes, W06 or W03 should supply them, or the user can grant the permission.
