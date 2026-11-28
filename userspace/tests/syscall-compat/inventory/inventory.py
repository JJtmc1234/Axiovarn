#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Syscall compatibility inventory for T014 (HOST-TOOL: runs on the host, no QEMU, no kernel code executed).

Parses the AX_LINUX_SYSCALLS X(name, nr) block of kernel/include/ax/syscall.h and writes
docs/SYSCALL-COMPAT-INVENTORY.md.

Usage:
  inventory.py                    write the doc
  inventory.py --check            exit 1 if the doc on disk differs from what would be generated
  inventory.py --stdout           print the doc
  inventory.py --verify-aarch64   assert 17 measured AArch64 numbers against asm-generic/unistd.h (HOST-TOOL)
  inventory.py --verify-numbers   compare the numbers with the host's asm/unistd_64.h (optional)

Deterministic: no timestamps. Inputs are the repo's syscall.h and, read with `git show` from pinned
commits (DISPATCH_REF below), L05's dispatcher sources. If a pinned commit is not in the local repo the
status cells say "unknown"; nothing is guessed. Category, priority and owner are curated in this file.
"""
import hashlib, os, re, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
HDR = os.path.join(ROOT, "kernel/include/ax/syscall.h")
OUT = os.path.join(ROOT, "docs/SYSCALL-COMPAT-INVENTORY.md")
UNISTD = "/usr/include/asm/unistd_64.h"

# Pinned evidence. Bump these deliberately and regenerate.
# Dispatcher + handler table as on main (pinned commit below).
DISPATCH_REF = "cc7178f8a5a27efce6b5f13500169ed7079319d2"
HANDLERS_PATH = "kernel/syscall/handlers.c"
OPSWIRE_PATH = "kernel/syscall/ops_wire.c"
PROC_H_PATH = "kernel/include/ax/proc.h"
BOOTOPS_PATH = "kernel/syscall/boot_ops.c"
GENERIC_UNISTD = "/usr/include/asm-generic/unistd.h"
# AArch64 uses the generic table with these feature macros (from memory of arch/arm64/include/uapi/asm/unistd.h;
# no arm64 headers are on this host, so this is an assumption stated in the doc, not a verified fact).
AARCH64_DEFS = ["-D__BITS_PER_LONG=64", "-D__ARCH_WANT_RENAMEAT", "-D__ARCH_WANT_NEW_STAT", "-D__ARCH_WANT_SET_GET_RLIMIT"]
# Numbers measured by L15 on three static aarch64 musl 1.2.6 guests (strace under qemu-aarch64, doc on
# agent/L15-W06-tr-stage0 0f723a0c section 2, relayed by L10). --verify-aarch64 asserts them against the host header.
A64_MEASURED = {"exit": 93, "exit_group": 94, "set_tid_address": 96, "futex": 98, "ioctl": 29, "openat": 56,
                "close": 57, "read": 63, "write": 64, "writev": 66, "fstat": 80, "brk": 214, "munmap": 215,
                "mmap": 222, "mprotect": 226, "clone": 220, "rt_sigprocmask": 135}
# Calls whose argument order or semantics differ, so a translator needs a number map AND an argument remap.
A64_ARGS = {
    "clone": "x86-64 clone(flags, stack, parent_tid, child_tid, tls); arm64 clone(flags, stack, parent_tid, tls, child_tid): swap args 4 and 5",
    "fork": "no number: emit clone(SIGCHLD, 0, 0, 0, 0)",
    "vfork": "no number: emit clone(CLONE_VM|CLONE_VFORK|SIGCHLD, 0, 0, 0, 0)",
    "dup2": "no number: dup3(old, new, 0), but dup2 with old == new returns new and dup3 returns -EINVAL: needs a special case",
    "pipe": "no number: pipe2(fds, 0)",
    "open": "no number: openat(AT_FDCWD, path, flags, mode): shift args right by one and insert dirfd",
    "stat": "no number: newfstatat(AT_FDCWD, path, buf, 0)",
    "lstat": "no number: newfstatat(AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW)",
    "arch_prctl": "no equivalent: AArch64 keeps the thread pointer in TPIDR_EL0 (clone CLONE_SETTLS); emulate ARCH_SET_FS in the translator",
}
# Curated replacements on AArch64 for x86-64 calls the generic table lacks (a hint, not derived).
A64_REPLACE = {
    "open": "openat", "creat": "openat(O_CREAT|O_WRONLY|O_TRUNC)", "stat": "newfstatat", "lstat": "newfstatat(AT_SYMLINK_NOFOLLOW)",
    "poll": "ppoll", "select": "pselect6", "access": "faccessat", "pipe": "pipe2", "dup2": "dup3",
    "fork": "clone(SIGCHLD)", "vfork": "clone(CLONE_VM|CLONE_VFORK|SIGCHLD)", "getdents": "getdents64",
    "mkdir": "mkdirat", "rmdir": "unlinkat(AT_REMOVEDIR)", "link": "linkat", "unlink": "unlinkat", "symlink": "symlinkat",
    "readlink": "readlinkat", "chmod": "fchmodat", "chown": "fchownat", "lchown": "fchownat(AT_SYMLINK_NOFOLLOW)",
    "rename": "renameat", "getpgrp": "getpgid(0)", "arch_prctl": "none: TLS is the TPIDR_EL0 register (set by the kernel at clone with CLONE_SETTLS)",
}
QEMU_TEST_PATH = "tests/qemu/syscall-ring3/selftest.c"
# QEMU: the syscall numbers the ring-3 selftest issues are read from the test source at DISPATCH_REF
# (`movl $N, %eax` before `syscall`). The test uses its own ops table (getpid constant, serial console, fake fork
# and wait4); it proves the dispatcher path, not a real process or VFS backend.
# W08 ran it on the host (run.sh from a checkout of main at DISPATCH_REF, kvm, -display none): rc=33, AXV-TEST PASS
# syscall.ring3_dispatch. The serial log is kept locally under ~/.cache/axiovarn/L10-W08/ring3 (not in the repo).
QEMU_RUN_NOTE = "W08 ran `tests/qemu/syscall-ring3/run.sh` from a checkout of main %s with ONE change: a scratch copy of the script that also archives `tests/boot` (the unmodified script fails to build at this commit: `kernel/drivers/pci/pci_selftest.c` includes `tests/boot/include/axv_test.h`, which run.sh does not extract; reported to L10). Result: qemu rc=33, `AXV-TEST PASS syscall.ring3_dispatch`, `RESULT: OK`. Serial log kept locally, not committed."
# Tests that run in QEMU but not through the dispatcher (L05 via L10; W08 did not check them).
QEMU_NOT_DISPATCHER = {"exit_group": "tests/qemu/exec uses a minimal syscall hook, not the dispatcher (per L05)"}

# Test group owners. W11 process/signal, W12 file/VFS, W13 memory, W14 time/poll/socket.
GROUP = {"process": "W11", "signal": "W11", "misc": "W11", "file": "W12", "vfs": "W12",
         "memory": "W13", "time": "W14", "net": "W14"}
GROUP_OVERRIDE = {"poll": "W14", "select": "W14"}

# name: (category, priority, why). Priorities:
#  P0 = musl static startup, stdio or fork/exec/wait of a basic shell cannot work without it.
#  P1 = a basic shell session and common toybox commands (ls, cat, cp, mv, rm, mkdir, ps, kill).
#  P2 = common, but a fallback exists or it is hit less often.
#  P3 = rare, optional, or not reached from musl paths in normal use.
# Notes are from reading musl 1.2.6 by hand: curated judgement, not machine-verified.
S = {
    "read": ("file", 0, "stdio, shell input"),
    "write": ("file", 0, "stdio, shell output"),
    "open": ("file", 0, "musl open() on x86-64"),
    "close": ("file", 0, "every program"),
    "stat": ("vfs", 1, "musl stat()"),
    "fstat": ("vfs", 0, "stdio checks the stream type on first use"),
    "lstat": ("vfs", 1, "ls -l, find, rm -r"),
    "poll": ("file", 1, "musl poll(); shells, toybox"),
    "lseek": ("file", 0, "stdio seeks, fseek, ftell"),
    "mmap": ("memory", 0, "malloc large allocations, thread stacks"),
    "mprotect": ("memory", 1, "guard pages, malloc, dynamic loader relro"),
    "munmap": ("memory", 0, "free of large blocks"),
    "brk": ("memory", 0, "malloc heap and musl startup"),
    "rt_sigaction": ("signal", 0, "signal(), sigaction(); shell job control"),
    "rt_sigprocmask": ("signal", 0, "fork, pthread_create, posix_spawn, abort"),
    "tkill": ("signal", 1, "musl raise() and pthread_kill"),
    "tgkill": ("signal", 1, "pthread_kill, abort()"),
    "rt_sigsuspend": ("signal", 1, "sigsuspend(); interactive shells, dash"),
    "setrlimit": ("process", 2, "setrlimit(), ulimit -S"),
    "rt_sigreturn": ("signal", 0, "signal return trampoline"),
    "ioctl": ("file", 0, "isatty, tcgetattr, TIOCGWINSZ; stdio on terminals"),
    "pread64": ("file", 2, "pread()"),
    "pwrite64": ("file", 2, "pwrite()"),
    "readv": ("file", 1, "readv(), stdio read paths"),
    "writev": ("file", 0, "stdio writes through writev"),
    "access": ("vfs", 1, "access(); shell PATH search"),
    "pipe": ("file", 1, "pipe(); shell pipelines"),
    "select": ("file", 2, "select(), toybox"),
    "sched_yield": ("process", 2, "sched_yield, spinning locks"),
    "mremap": ("memory", 2, "realloc of large blocks"),
    "madvise": ("memory", 2, "malloc free"),
    "dup": ("file", 1, "dup()"),
    "dup2": ("file", 0, "shell redirections"),
    "nanosleep": ("time", 2, "nanosleep(), sleep(1)"),
    "getpid": ("process", 1, "getpid(), abort"),
    "clone": ("process", 1, "pthread_create, posix_spawn"),
    "fork": ("process", 0, "shell command launch"),
    "vfork": ("process", 2, "vfork()"),
    "execve": ("process", 0, "shell command launch"),
    "exit": ("process", 0, "thread exit"),
    "wait4": ("process", 0, "wait(), waitpid()"),
    "kill": ("signal", 1, "kill(1), shell job control"),
    "uname": ("misc", 1, "uname(1), many scripts"),
    "fcntl": ("file", 0, "stdio fopen cloexec, F_DUPFD, F_GETFL"),
    "flock": ("file", 3, "flock()"),
    "fsync": ("file", 2, "fsync()"),
    "ftruncate": ("file", 2, "ftruncate(), truncate(1)"),
    "getdents": ("vfs", 3, "legacy dirent; musl readdir uses getdents64"),
    "getcwd": ("vfs", 1, "getcwd(), pwd"),
    "chdir": ("vfs", 1, "cd builtin"),
    "fchdir": ("vfs", 2, "fchdir()"),
    "rename": ("vfs", 1, "mv(1), rename()"),
    "mkdir": ("vfs", 1, "mkdir(1)"),
    "rmdir": ("vfs", 1, "rmdir(1), remove()"),
    "creat": ("file", 3, "creat()"),
    "link": ("vfs", 2, "ln(1)"),
    "unlink": ("vfs", 1, "rm(1), remove()"),
    "symlink": ("vfs", 2, "ln -s"),
    "readlink": ("vfs", 1, "readlink(), realpath"),
    "chmod": ("vfs", 1, "chmod(1)"),
    "fchmod": ("vfs", 2, "fchmod()"),
    "chown": ("vfs", 2, "chown(1)"),
    "fchown": ("vfs", 2, "fchown()"),
    "lchown": ("vfs", 3, "lchown()"),
    "umask": ("vfs", 1, "umask builtin"),
    "gettimeofday": ("time", 2, "gettimeofday(), date"),
    "getrlimit": ("process", 2, "getrlimit(), ulimit"),
    "getrusage": ("process", 3, "getrusage(), time(1)"),
    "times": ("process", 3, "times(), shell time builtin"),
    "getuid": ("process", 1, "id(1), whoami"),
    "getgid": ("process", 1, "id(1)"),
    "setuid": ("process", 2, "setuid(); su, login"),
    "setgid": ("process", 2, "setgid(); su, login"),
    "geteuid": ("process", 1, "geteuid(); shell prompt"),
    "getegid": ("process", 1, "getegid()"),
    "setpgid": ("process", 1, "shell job control"),
    "getppid": ("process", 2, "getppid(), ps"),
    "getpgrp": ("process", 2, "getpgrp()"),
    "setsid": ("process", 2, "setsid(); login, daemons"),
    "setreuid": ("process", 3, "setreuid()"),
    "setregid": ("process", 3, "setregid()"),
    "getgroups": ("process", 2, "getgroups(), id(1)"),
    "setgroups": ("process", 3, "setgroups(); login"),
    "getpgid": ("process", 2, "getpgid()"),
    "getsid": ("process", 3, "getsid()"),
    "sigaltstack": ("signal", 3, "sigaltstack()"),
    "arch_prctl": ("process", 0, "ARCH_SET_FS: musl sets the thread pointer at startup"),
    "gettid": ("process", 2, "gettid(), pthread_self paths"),
    "futex": ("process", 1, "musl locks, pthread, call_once"),
    "set_tid_address": ("process", 0, "musl startup calls it"),
    "getdents64": ("vfs", 0, "musl readdir; ls, find, glob"),
    "clock_gettime": ("time", 1, "clock_gettime(), time()"),
    "clock_getres": ("time", 3, "clock_getres()"),
    "clock_nanosleep": ("time", 2, "clock_nanosleep(), sleep()"),
    "exit_group": ("process", 0, "exit(), every program end"),
    "openat": ("file", 0, "openat(); musl uses it for some opens"),
    "mkdirat": ("vfs", 2, "mkdirat()"),
    "unlinkat": ("vfs", 2, "unlinkat(), fts, rm -r"),
    "renameat": ("vfs", 3, "renameat()"),
    "newfstatat": ("vfs", 1, "fstatat()"),
    "readlinkat": ("vfs", 2, "readlinkat()"),
    "faccessat": ("vfs", 2, "faccessat()"),
    "fchmodat": ("vfs", 2, "fchmodat()"),
    "set_robust_list": ("process", 3, "pthread_create (musl ignores failure)"),
    "pipe2": ("file", 1, "pipe2(), O_CLOEXEC pipes"),
    "dup3": ("file", 1, "dup3()"),
    "prlimit64": ("process", 3, "prlimit()"),
    "getrandom": ("misc", 2, "getrandom(); hash seeds, tools"),
    "reboot": ("misc", 1, "init ends a QEMU test run; poweroff(8)"),
}

# Proposals: Linux syscalls NOT in the subset on main. name: (priority, group, why).
# Numbers are looked up in NUMS. "proposed" marks calls L05 has on a branch but not on main.
PROPOSED_NOT_ON_MAIN = {}  # name -> commit, for calls proposed by L05 on a branch but not yet on main
PROPOSALS = {
    "utimensat": (1, "W12", "touch(1), cp -p, mv across fs"),
    "time": (2, "W14", "time(); musl uses clock_gettime but old callers and toybox may issue it"),
    "statfs": (2, "W12", "df(1), statvfs()"),
    "fstatfs": (2, "W12", "fstatvfs()"),
    "truncate": (2, "W12", "truncate(1)"),
    "fchownat": (2, "W12", "fchownat(), chown -h"),
    "symlinkat": (3, "W12", "symlinkat()"),
    "linkat": (3, "W12", "linkat()"),
    "mknod": (2, "W12", "mknod(1), mkfifo(1)"),
    "mknodat": (3, "W12", "mknodat()"),
    "chroot": (3, "W12", "chroot(1), init scripts"),
    "sync": (2, "W12", "sync(1)"),
    "syncfs": (3, "W12", "syncfs()"),
    "fdatasync": (2, "W12", "fdatasync()"),
    "sendfile": (3, "W12", "sendfile(); cp fast path"),
    "preadv": (3, "W12", "preadv()"),
    "pwritev": (3, "W12", "pwritev()"),
    "preadv2": (3, "W12", "preadv2()"),
    "pwritev2": (3, "W12", "pwritev2()"),
    "copy_file_range": (3, "W12", "cp(1) fast path on newer toybox"),
    "fallocate": (3, "W12", "fallocate(), posix_fallocate"),
    "fadvise64": (3, "W12", "posix_fadvise()"),
    "statx": (3, "W12", "fstatat fallback on some arches; toybox may probe"),
    "renameat2": (3, "W12", "mv -n; renameat2()"),
    "faccessat2": (3, "W12", "faccessat() with flags"),
    "fchmodat2": (3, "W12", "fchmodat() with AT_SYMLINK_NOFOLLOW"),
    "execveat": (3, "W11", "fexecve()"),
    "mount": (2, "W12", "mount(1); init"),
    "umount2": (2, "W12", "umount(1)"),
    "pivot_root": (3, "W12", "switch_root"),
    "inotify_init1": (3, "W12", "inotify"),
    "inotify_add_watch": (3, "W12", "inotify"),
    "inotify_rm_watch": (3, "W12", "inotify"),
    "getxattr": (3, "W12", "xattr"),
    "setxattr": (3, "W12", "xattr"),
    "listxattr": (3, "W12", "xattr"),
    "flistxattr": (3, "W12", "xattr"),
    "readahead": (3, "W12", "readahead()"),
    "splice": (3, "W12", "splice()"),
    "tee": (3, "W12", "tee()"),
    "rt_sigpending": (2, "W11", "sigpending()"),
    "rt_sigtimedwait": (2, "W11", "sigtimedwait(), sigwait"),
    "rt_sigqueueinfo": (3, "W11", "sigqueue()"),
    "pause": (2, "W11", "pause()"),
    "waitid": (2, "W11", "waitid()"),
    "prctl": (2, "W11", "prctl(); pthread_setname_np, toybox"),
    "getresuid": (3, "W11", "getresuid()"),
    "getresgid": (3, "W11", "getresgid()"),
    "setresuid": (3, "W11", "setresuid(); su"),
    "setresgid": (3, "W11", "setresgid(); su"),
    "getpriority": (3, "W11", "nice, renice"),
    "setpriority": (3, "W11", "nice, renice"),
    "sched_getaffinity": (2, "W11", "nproc, sysconf(_SC_NPROCESSORS_ONLN)"),
    "sched_setaffinity": (3, "W11", "taskset"),
    "sched_setscheduler": (3, "W11", "chrt"),
    "sched_getscheduler": (3, "W11", "pthread, chrt"),
    "sched_getparam": (3, "W11", "pthread"),
    "sched_setparam": (3, "W11", "pthread"),
    "sched_get_priority_max": (3, "W11", "pthread"),
    "sched_get_priority_min": (3, "W11", "pthread"),
    "sched_rr_get_interval": (3, "W11", "rare"),
    "getcpu": (3, "W11", "sched_getcpu()"),
    "get_robust_list": (3, "W11", "rare"),
    "capget": (3, "W11", "capabilities"),
    "capset": (3, "W11", "capabilities"),
    "unshare": (3, "W11", "namespaces"),
    "membarrier": (3, "W11", "rare"),
    "personality": (3, "W11", "setarch"),
    "ptrace": (3, "W11", "strace, debuggers"),
    "kcmp": (3, "W11", "rare"),
    "sysinfo": (2, "W11", "uptime(1), free(1), sysconf"),
    "sethostname": (3, "W11", "hostname(1)"),
    "setdomainname": (3, "W11", "domainname(1)"),
    "syslog": (3, "W11", "dmesg(1) (relates to T011)"),
    "ioperm": (3, "W11", "x86 port access"),
    "iopl": (3, "W11", "x86 port access"),
    "vhangup": (3, "W11", "login"),
    "memfd_create": (3, "W13", "memfd_create()"),
    "msync": (2, "W13", "msync()"),
    "mlock": (3, "W13", "mlock()"),
    "munlock": (3, "W13", "munlock()"),
    "mincore": (3, "W13", "mincore()"),
    "settimeofday": (3, "W14", "date -s"),
    "clock_settime": (3, "W14", "date -s, hwclock"),
    "setitimer": (2, "W14", "alarm-like timers"),
    "getitimer": (3, "W14", "getitimer()"),
    "alarm": (2, "W14", "alarm(); shell timeouts"),
    "timer_create": (3, "W14", "POSIX timers"),
    "timer_settime": (3, "W14", "POSIX timers"),
    "timer_delete": (3, "W14", "POSIX timers"),
    "timerfd_create": (3, "W14", "timerfd"),
    "timerfd_settime": (3, "W14", "timerfd"),
    "timerfd_gettime": (3, "W14", "timerfd"),
    "ppoll": (2, "W14", "ppoll(); musl pselect/ppoll paths"),
    "pselect6": (2, "W14", "pselect()"),
    "epoll_create1": (3, "W14", "epoll"),
    "epoll_ctl": (3, "W14", "epoll"),
    "epoll_wait": (3, "W14", "epoll"),
    "epoll_pwait": (3, "W14", "epoll"),
    "eventfd": (3, "W14", "eventfd (legacy)"),
    "eventfd2": (3, "W14", "eventfd"),
    "socket": (3, "W14", "sockets; musl has no socketcall on x86-64, it calls these directly"),
    "socketpair": (3, "W14", "socketpair()"),
    "bind": (3, "W14", "sockets"),
    "listen": (3, "W14", "sockets"),
    "connect": (3, "W14", "sockets"),
    "accept": (3, "W14", "sockets"),
    "accept4": (3, "W14", "sockets"),
    "sendto": (3, "W14", "sockets"),
    "recvfrom": (3, "W14", "sockets"),
    "sendmsg": (3, "W14", "sockets"),
    "recvmsg": (3, "W14", "sockets"),
    "shutdown": (3, "W14", "sockets"),
    "getsockname": (3, "W14", "sockets"),
    "getpeername": (3, "W14", "sockets"),
    "setsockopt": (3, "W14", "sockets"),
    "getsockopt": (3, "W14", "sockets"),
}

NUMS = {
    "accept": 43,
    "accept4": 288,
    "alarm": 37,
    "bind": 49,
    "capget": 125,
    "capset": 126,
    "chroot": 161,
    "clock_settime": 227,
    "connect": 42,
    "copy_file_range": 326,
    "epoll_create1": 291,
    "epoll_ctl": 233,
    "epoll_pwait": 281,
    "epoll_wait": 232,
    "eventfd": 284,
    "eventfd2": 290,
    "execveat": 322,
    "faccessat2": 439,
    "fadvise64": 221,
    "fallocate": 285,
    "fchmodat2": 452,
    "fchownat": 260,
    "fdatasync": 75,
    "flistxattr": 196,
    "fstatfs": 138,
    "futimesat": 261,
    "get_robust_list": 274,
    "getcpu": 309,
    "getitimer": 36,
    "getpeername": 52,
    "getpriority": 140,
    "getresgid": 120,
    "getresuid": 118,
    "getrusage": 98,
    "getsockname": 51,
    "getsockopt": 55,
    "getxattr": 191,
    "inotify_add_watch": 254,
    "inotify_init1": 294,
    "inotify_rm_watch": 255,
    "ioperm": 173,
    "iopl": 172,
    "kcmp": 312,
    "lchown": 94,
    "linkat": 265,
    "listen": 50,
    "listxattr": 194,
    "membarrier": 324,
    "memfd_create": 319,
    "mincore": 27,
    "mknod": 133,
    "mknodat": 259,
    "mlock": 149,
    "mount": 165,
    "msync": 26,
    "munlock": 150,
    "pause": 34,
    "personality": 135,
    "pivot_root": 155,
    "ppoll": 271,
    "prctl": 157,
    "preadv": 295,
    "preadv2": 327,
    "pselect6": 270,
    "ptrace": 101,
    "pwritev": 296,
    "pwritev2": 328,
    "readahead": 187,
    "recvfrom": 45,
    "recvmsg": 47,
    "renameat2": 316,
    "rt_sigpending": 127,
    "rt_sigqueueinfo": 129,
    "rt_sigsuspend": 130,
    "rt_sigtimedwait": 128,
    "sched_get_priority_max": 146,
    "sched_get_priority_min": 147,
    "sched_getaffinity": 204,
    "sched_getparam": 143,
    "sched_getscheduler": 145,
    "sched_rr_get_interval": 148,
    "sched_setaffinity": 203,
    "sched_setparam": 142,
    "sched_setscheduler": 144,
    "sendfile": 40,
    "sendmsg": 46,
    "sendto": 44,
    "setdomainname": 171,
    "sethostname": 170,
    "setitimer": 38,
    "setpgid": 109,
    "setpriority": 141,
    "setresgid": 119,
    "setresuid": 117,
    "setrlimit": 160,
    "setsockopt": 54,
    "settimeofday": 164,
    "setxattr": 188,
    "shutdown": 48,
    "socket": 41,
    "socketpair": 53,
    "splice": 275,
    "statfs": 137,
    "statx": 332,
    "symlinkat": 266,
    "sync": 162,
    "syncfs": 306,
    "sysinfo": 99,
    "syslog": 103,
    "tee": 276,
    "tgkill": 234,
    "time": 201,
    "timer_create": 222,
    "timer_delete": 226,
    "timer_settime": 223,
    "timerfd_create": 283,
    "timerfd_gettime": 287,
    "timerfd_settime": 286,
    "tkill": 200,
    "truncate": 76,
    "umount2": 166,
    "unshare": 272,
    "utimensat": 280,
    "vhangup": 153,
    "waitid": 247,
}

CAT_ORDER = ["process", "signal", "file", "vfs", "memory", "time", "net", "misc"]


def die(msg):
    print("inventory.py: " + msg, file=sys.stderr)
    sys.exit(2)


def git(*args):
    """Run git in ROOT; return stdout text or None on any failure."""
    try:
        r = subprocess.run(["git", "-C", ROOT] + list(args), capture_output=True, text=True)
    except OSError:
        return None
    return r.stdout if r.returncode == 0 else None


def parse_header(path):
    text = open(path).read().replace("\\\n", " ")
    m = re.search(r"#define\s+AX_LINUX_SYSCALLS\(X\)(.*?)(?=\n\s*\n|\n#|\nenum)", text, re.S)
    if not m:
        die("AX_LINUX_SYSCALLS block not found in " + path)
    items = [(n, int(v)) for n, v in re.findall(r"X\((\w+),\s*(\d+)\)", m.group(1))]
    if len({n for n, _ in items}) != len(items) or len({v for _, v in items}) != len(items):
        die("duplicate name or number in the subset")
    return sorted(items, key=lambda t: t[1]), hashlib.sha256(text.encode()).hexdigest()[:12]


def parse_dispatcher():
    """Read the pinned dispatcher commit. Returns None if the commit is not available locally, else
    {'reg': {syscall: handler_fn}, 'needs': {syscall: set(ops fields)}, 'wired': set(ops fields), 'proc_h': bool}."""
    if git("cat-file", "-e", DISPATCH_REF + "^{commit}") is None:
        return None
    src = git("show", "%s:%s" % (DISPATCH_REF, HANDLERS_PATH))
    if src is None:
        return None
    reg = dict((m.group(1), m.group(2)) for m in
               re.finditer(r"REG\(AX_SYS_(\w+),\s*(\w+),", src))
    # Function bodies, found by brace matching from the "{" that ends a column-0 definition header.
    funcs = {}
    for m in re.finditer(r"^(?:static\s+)?[A-Za-z_][\w \*]*?\b(\w+)\s*\([^;{]*\)\s*\{", src, re.M):
        if m.group(1) in ("if", "for", "while", "switch"):
            continue
        depth, i = 1, m.end()
        while i < len(src) and depth:
            depth += (src[i] == "{") - (src[i] == "}")
            i += 1
        funcs.setdefault(m.group(1), src[m.end():i])

    def fields(fn, seen):
        if fn in seen or fn not in funcs:
            return set()
        seen.add(fn)
        body = funcs[fn]
        out = set(re.findall(r"\b(?:OPS|ax_ops)->(\w+)", body))
        out.discard("fds_bound")  # a flag, not a backend hook
        for callee in set(re.findall(r"\b(\w+)\s*\(", body)):
            out |= fields(callee, seen)
        return out
    needs = {nr: fields(fn, set()) for nr, fn in reg.items()}
    qsrc = git("show", "%s:%s" % (DISPATCH_REF, QEMU_TEST_PATH)) or ""
    qnrs = {int(x) for x in re.findall(r"movl\s+\$(\d+),\s*%eax", qsrc)}
    proc_h = git("cat-file", "-e", "%s:%s" % (DISPATCH_REF, PROC_H_PATH)) is not None
    wired = set()
    wire = git("show", "%s:%s" % (DISPATCH_REF, OPSWIRE_PATH))
    if wire is not None and proc_h:  # ops_wire.c compiles to nothing without <ax/proc.h>
        wired = set(re.findall(r"^\s*\.(\w+)\s*=", wire, re.M))
    boot = git("show", "%s:%s" % (DISPATCH_REF, BOOTOPS_PATH))
    if boot is not None:
        # Slots assigned in the boot ops table of a NORMAL build. Lines inside `#ifdef AX_TEST_BUILD` (or
        # AX_BOOT_NO_CONSOLE, AX_NEG_*) are skipped: test-only or optional-off configurations.
        stack = []
        for line in boot.split("\n"):
            s = line.strip()
            if s.startswith("#if"):
                stack.append(bool(re.match(r"#ifdef\s+(AX_TEST_BUILD|AX_BOOT_NO_CONSOLE|AX_NEG_\w+)\b", s)))
            elif s.startswith("#endif") and stack:
                stack.pop()
            elif not any(stack):
                m = re.match(r"\.(\w+)\s*=", s)
                if m:
                    wired.add(m.group(1))
    return {"reg": reg, "needs": needs, "wired": wired, "proc_h": proc_h, "qemu_nrs": qnrs}


def aarch64_table():
    """{name: number} of the generic (AArch64) syscall table from the host's asm-generic/unistd.h, via gcc -E -dM.
    Returns (table, header_sha_prefix) or (None, None) when the header or gcc is missing."""
    if not os.path.exists(GENERIC_UNISTD):
        return None, None
    try:
        r = subprocess.run(["gcc", "-E", "-dM"] + AARCH64_DEFS + [GENERIC_UNISTD], capture_output=True, text=True)
    except OSError:
        return None, None
    if r.returncode != 0:
        return None, None
    mac = dict((m.group(1), m.group(2).strip()) for m in re.finditer(r"#define (\w+) (.*)", r.stdout))
    tab = {}
    for k, v in mac.items():
        if k.startswith("__NR_") and not k.startswith("__NR_syscalls"):
            v = mac.get(v, v)
            if v.isdigit():
                tab[k[5:]] = int(v)
    sha = hashlib.sha256(open(GENERIC_UNISTD, "rb").read()).hexdigest()[:12]
    return tab, sha


def build():
    items, digest = parse_header(HDR)
    names = {n for n, _ in items}
    missing, extra = sorted(names - set(S)), sorted(set(S) - names)
    if missing or extra:
        die("curated table out of sync with header: missing=%s extra=%s" % (missing, extra))
    for n in PROPOSALS:
        if n not in NUMS:
            die("proposal %s has no number" % n)
        if n in names:
            die("proposal %s is already in the subset" % n)
    d = parse_dispatcher()
    a64, a64sha = aarch64_table()
    hdr_commit = (git("log", "-1", "--format=%h", "--", "kernel/include/ax/syscall.h") or "").strip() or "unknown"
    short = DISPATCH_REF[:8]
    out = []
    w = out.append
    w("# Syscall compatibility inventory")
    w("")
    w("Generated by `userspace/tests/syscall-compat/inventory/inventory.py` (T014, L10-W08). Do not edit by hand;")
    w("run `python3 userspace/tests/syscall-compat/inventory/inventory.py` and commit the result. `--check` exits 1 when this file is stale.")
    w("")
    w("**Generated from main commit `%s`** (the pinned `DISPATCH_REF`). The tool reads the dispatcher and QEMU-test sources of that commit with `git show`, and the subset from the working tree, which must be that commit or a descendant." % DISPATCH_REF)
    w("")
    w("Evidence: **HOST-TOOL**. The script ran on the host Linux, parsed `kernel/include/ax/syscall.h`, and read L05's dispatcher sources with `git show` from pinned commit `%s`. The script itself executes no kernel code and runs nothing in QEMU; the QEMU column rests on a separate run described below." % short)
    w("")
    w("Source of the subset: `kernel/include/ax/syscall.h` (last changed on main in `%s`; sha256 prefix of the normalized text `%s`), %d syscalls in `AX_LINUX_SYSCALLS`." % (hdr_commit, digest, len(items)))
    w("Dispatcher source: `%s` (main), files `%s`, `%s`, `%s`." % (DISPATCH_REF, HANDLERS_PATH, OPSWIRE_PATH, BOOTOPS_PATH))
    w("")
    w("## How to read this")
    w("")
    w("- **Cat**: process, signal, file (fd-based I/O), vfs (path-based filesystem calls), memory, time, net, misc. Curated by hand.")
    w("- **Pri** (needed by musl startup or a basic shell): P0 musl static startup, stdio or fork/exec/wait cannot work without it. P1 a basic shell session and common toybox commands. P2 common, but a fallback exists or it is hit less often. P3 rare or optional. Notes come from reading musl 1.2.6 by hand: curated judgement, not machine-verified.")
    w("- **ABI** (numbered in the ABI): the number is in `AX_LINUX_SYSCALLS` on this tree, at the header commit above. This is true for every row by construction.")
    w("- **Handler** (handler present): `REG(AX_SYS_<name>, ...)` in `ax_syscall_init()` of `handlers.c` at `%s`. A handler is only the dispatcher side: argument checks, user copies and a call into a backend." % short)
    w("- **Backend** (backend present): a static scan of the handler (and static helpers it calls) for the `OPS->field` backend hooks it needs, compared with the fields that kernel code at `%s` actually assigns (`ops_wire.c`). Without a backend the handler returns -ENOSYS. `none` = the needed hooks are assigned nowhere in `kernel/` at that commit; `n/a` = the handler needs no hook; `unknown` = the pinned commit is not available locally. The backends are written by L07 (VFS, e.g. agent/L07-W14 13ae22e) and the L05-W11 adapters (agent/L05-W11 2a139a8); neither is on main nor in the pinned commit, so they are not credited here. Test code that supplies fake ops is not counted." % short)
    w("- **QEMU** (tested in QEMU): the syscall numbers that `tests/qemu/syscall-ring3/selftest.c` issues at the pinned commit (read from the test source by the script), exercised through the real dispatcher with the test's own ops table (mostly stubs: see the test source; the backends of the real kernel are not involved). `no` means no QEMU test through the dispatcher is known; everything else is host-tested against fakes at best.")
    w("- **AArch64**: whether the name exists in the asm-generic syscall table (see the AArch64 section); the number is the generic one.")
    w("- **Owner**: test group. W11 process/signal (and misc), W12 file/VFS, W13 memory, W14 time/poll/socket. Rule: process, signal, misc -> W11; file, vfs -> W12; memory -> W13; time, net -> W14. Overrides: poll and select -> W14 (waiting on fds).")
    w("")
    w("## Summary")
    w("")
    w("| Category | Count | P0 | P1 | P2 | P3 | Owner |")
    w("|---|---|---|---|---|---|---|")
    for c in CAT_ORDER:
        rows = [n for n, _ in items if S[n][0] == c]
        pc = [sum(1 for n in rows if S[n][1] == p) for p in range(4)]
        w("| %s | %d | %d | %d | %d | %d | %s |" % (c, len(rows), pc[0], pc[1], pc[2], pc[3], GROUP[c]))
    tot = [sum(1 for n, _ in items if S[n][1] == p) for p in range(4)]
    w("| **total** | %d | %d | %d | %d | %d | |" % (len(items), tot[0], tot[1], tot[2], tot[3]))
    w("")
    by_group = {}
    for n, _ in items:
        by_group.setdefault(GROUP_OVERRIDE.get(n, GROUP[S[n][0]]), []).append(n)
    w("Subset syscalls per test group: " + ", ".join("%s %d" % (g, len(by_group[g])) for g in sorted(by_group)) + ".")
    w("")

    def handler_cell(n):
        if d is None:
            return "unknown"
        return "yes @%s" % short if n in d["reg"] else "no @%s" % short

    def backend_cell(n):
        if d is None:
            return "unknown"
        if n not in d["reg"]:
            return "n/a (no handler)"
        need = d["needs"][n]
        if not need:
            return "n/a @%s" % short
        miss = sorted(need - d["wired"])
        if not miss:
            return "yes @%s" % short
        if len(miss) == len(need):
            return "none @%s (needs %s)" % (short, ", ".join(miss))
        return "partial @%s (missing %s)" % (short, ", ".join(miss))

    nr_of = dict(items)

    def qemu_cell(n):
        if d is not None and nr_of[n] in d["qemu_nrs"]:
            return "yes, test ops table @%s (W08 run, rc=33)" % short
        if n in QEMU_NOT_DISPATCHER:
            return "no (%s)" % QEMU_NOT_DISPATCHER[n]
        return "no"

    def a64_cell(n):
        if a64 is None:
            return "unknown"
        return "yes (%d)" % a64[n] if n in a64 else "no"

    nh = sum(1 for n, _ in items if d and n in d["reg"])
    nb = sum(1 for n, _ in items if d and n in d["reg"] and d["needs"][n] and not (d["needs"][n] - d["wired"]))
    nq = sum(1 for n, nr in items if d and nr in d["qemu_nrs"])
    if d is None:
        w("Pinned dispatcher commit `%s` is not in this repository: handler, backend status are `unknown`." % short)
    else:
        w("At `%s`: %d of %d subset syscalls have a handler; %d have every needed backend hook wired in `kernel/`; %d are exercised by the ring-3 QEMU selftest (test ops table, not real backends)." % (short, nh, len(items), nb, nq))
        w("")
        w(QEMU_RUN_NOTE % short)
        reg_not_subset = sorted(set(d["reg"]) - names)
        if reg_not_subset:
            w("Registered by the dispatcher but not in the subset on this tree: %s." % ", ".join(reg_not_subset))
    w("")
    w("## Subset inventory (by number)")
    w("")
    w("| Nr | Name | Cat | Pri | ABI | Handler | Backend | QEMU | Owner | AArch64 | Why / used by |")
    w("|---|---|---|---|---|---|---|---|---|---|---|")
    for n, nr in items:
        c, p, why = S[n]
        w("| %d | %s | %s | P%d | yes @%s | %s | %s | %s | %s | %s | %s |" % (
            nr, n, c, p, hdr_commit, handler_cell(n), backend_cell(n), qemu_cell(n),
            GROUP_OVERRIDE.get(n, GROUP[c]), a64_cell(n), why))
    w("")
    w("## AArch64 guest gap list")
    w("")
    if a64 is None:
        w("Unknown: `%s` or `gcc` is not available on this host." % GENERIC_UNISTD)
    else:
        gap = [n for n, _ in items if n not in a64]
        w("Evidence: **HOST-TOOL**. Source: `%s` (sha256 prefix `%s`), expanded with `gcc -E -dM %s`. The generic table has no `open`, `stat`, `pipe`, `dup2`, `fork` and so on: they are replaced by `openat`, `newfstatat`, `pipe2`, `dup3`, `clone`." % (GENERIC_UNISTD, a64sha, " ".join(AARCH64_DEFS)))
        w("Assumption, not verified on this host (no arm64 headers installed): AArch64 uses the generic table with `__ARCH_WANT_RENAMEAT`, `__ARCH_WANT_NEW_STAT` and `__ARCH_WANT_SET_GET_RLIMIT` and nothing legacy. \"yes (N)\" in the AArch64 column means the name exists in that table with generic number N; AArch64 numbers differ from x86-64 and must not reuse `AX_SYS_*` values.")
        w("")
        w("%d of %d subset syscalls exist in the generic table; %d do not. Replacements below are curated hints, not derived." % (len(items) - len(gap), len(items), len(gap)))
        w("")
        w("| x86-64 Nr | Name | Pri | Owner | Use on AArch64 |")
        w("|---|---|---|---|---|")
        for n, nr in items:
            if n in gap:
                w("| %d | %s | P%d | %s | %s |" % (nr, n, S[n][1], GROUP_OVERRIDE.get(n, GROUP[S[n][0]]), A64_REPLACE.get(n, "no known replacement").replace("|", "\\|")))
        w("")
        w("Argument or semantic differences a translator must handle (curated):")
        w("")
        w("| Name | Difference |")
        w("|---|---|")
        for n in sorted(A64_ARGS):
            w("| %s | %s |" % (n, A64_ARGS[n].replace("|", "\\|")))
        w("")
        w("Cross-check: the %d numbers measured by L15 on static aarch64 musl 1.2.6 guests (exit 93, exit_group 94, ... see `A64_MEASURED` in the tool) are asserted against the header by `inventory.py --verify-aarch64`. Measured source: agent/L15-W06-tr-stage0 `0f723a0c` section 2, relayed by L10; W08 did not run those guests." % len(A64_MEASURED))
        nonrep = [n for n in gap if n not in A64_REPLACE]
        if nonrep:
            w("")
            w("Gap names without a curated replacement: %s." % ", ".join(nonrep))
    w("")
    w("## P0 list")
    w("")
    w("What the first musl hello-world and a fork/exec/wait shell cannot do without: " +
      ", ".join(n for n, _ in items if S[n][1] == 0) + ".")
    if d is not None:
        p0_missing = [n for n, _ in items if S[n][1] == 0 and n not in d["reg"]]
        w("")
        w("P0 syscalls with no handler at `%s`: %s." % (short, ", ".join(p0_missing) if p0_missing else "none"))
    w("")
    w("## Proposals: Linux syscalls not in the subset (for L05, relayed by L10)")
    w("")
    w("These are NOT in `AX_LINUX_SYSCALLS` on main. They are proposals, not decisions: L05 owns the ABI header. Numbers are Linux x86-64.")
    w("Basis: a grep of musl 1.2.6 `src/` and `arch/x86_64` for `SYS_*` uses plus typical toybox commands, curated by hand. Priority has the same meaning as above.")
    w("`proposed` = L05 has it on a branch (commit shown) but not on main. None right now.")
    w("")
    w("| Nr | Name | Pri | Owner | Status | Why |")
    w("|---|---|---|---|---|---|")
    for n, (p, g, why) in sorted(PROPOSALS.items(), key=lambda kv: (kv[1][0], NUMS[kv[0]])):
        st = "proposed by L05 @%s, not on main" % PROPOSED_NOT_ON_MAIN[n] if n in PROPOSED_NOT_ON_MAIN else "not in subset"
        hd = ""
        if d is not None and n in d["reg"]:
            st += "; handler registered @%s" % short
        w("| %d | %s | P%d | %s | %s | %s |" % (NUMS[n], n, p, g, st, why))
    w("")
    p1 = sorted((n for n, (p, g, _) in PROPOSALS.items() if p == 1), key=lambda n: NUMS[n])
    w("Highest value first (P1): " + ", ".join(p1) + ".")
    w("")
    return "\n".join(out)


def verify_numbers():
    if not os.path.exists(UNISTD):
        die("missing " + UNISTD)
    host = dict((m.group(1), int(m.group(2))) for m in re.finditer(r"#define\s+__NR_(\w+)\s+(\d+)", open(UNISTD).read()))
    items, _ = parse_header(HDR)
    bad = [(n, v, host.get(n)) for n, v in items if host.get(n) != v]
    bad += [(n, NUMS[n], host.get(n)) for n in PROPOSALS if host.get(n) != NUMS[n]]
    for b in bad:
        print("MISMATCH %s: table %s, host %s" % b)
    print("verify-numbers: %s (%d checked)" % ("FAIL" if bad else "ok", len(items) + len(PROPOSALS)))
    return 1 if bad else 0


def verify_aarch64():
    tab, sha = aarch64_table()
    if tab is None:
        die("cannot expand %s (header or gcc missing)" % GENERIC_UNISTD)
    bad = [(n, v, tab.get(n)) for n, v in sorted(A64_MEASURED.items()) if tab.get(n) != v]
    for b in bad:
        print("MISMATCH %s: measured %s, header %s" % b)
    print("verify-aarch64: %s (%d checked against %s, sha256 %s)" % ("FAIL" if bad else "ok", len(A64_MEASURED), GENERIC_UNISTD, sha))
    return 1 if bad else 0


def main(argv):
    if "--verify-aarch64" in argv:
        return verify_aarch64()
    if "--verify-numbers" in argv:
        return verify_numbers()
    doc = build()
    if "--stdout" in argv:
        sys.stdout.write(doc)
        return 0
    if "--check" in argv:
        cur = open(OUT).read() if os.path.exists(OUT) else None
        if cur != doc:
            print("STALE: %s differs from the generated inventory; run inventory.py" % os.path.relpath(OUT, ROOT), file=sys.stderr)
            return 1
        print("inventory.py --check: ok")
        return 0
    with open(OUT, "w") as f:
        f.write(doc)
    print("wrote " + os.path.relpath(OUT, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
