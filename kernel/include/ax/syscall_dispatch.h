/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * ax/syscall_dispatch.h - kernel-side syscall dispatch interface (SPEC).
 *
 * Header only. Declares the contract between the arch entry stub (T006/T013),
 * the dispatcher, and the per-syscall handlers (T008 owners). It implements
 * nothing. Numbers and errnos come from <ax/syscall.h> (W01, docs/SYSCALL-ABI.md).
 * Full rationale: docs/SYSCALL-KERNEL.md.
 */
#ifndef AX_SYSCALL_DISPATCH_H
#define AX_SYSCALL_DISPATCH_H

#include <stddef.h>
#include <stdint.h>
#include <ax/syscall.h>
#include <ax/abi_types.h>
#include <ax/user_range.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Syscall return value: >= 0 success, -AX_Exxx on error (as in rax). */
typedef int64_t ax_sysret_t;

/* AX_SYSCALL_MAX_ARGS and AX_MAX_ERRNO come from <ax/syscall.h>. */
#define AX_IS_ERR(r)  ((uint64_t)(r) >= (uint64_t)-(int64_t)AX_MAX_ERRNO)
#define AX_ERR(e)     ((ax_sysret_t)-(e))

/*
 * Saved user register state at syscall entry. Filled by the arch stub.
 * Linux x86-64 convention: number in rax; args rdi, rsi, rdx, r10, r8, r9;
 * return in rax; rcx and r11 clobbered by SYSCALL/SYSRET (hold user rip/rflags).
 * Arch-neutral code only uses the fields below; arch code may embed this
 * as the first member of a larger frame.
 */
typedef struct ax_syscall_frame {
    uint64_t nr;                              /* 0   syscall number */
    uint64_t arg[AX_SYSCALL_MAX_ARGS];        /* 8   raw user arguments rdi rsi rdx r10 r8 r9 */
    uint64_t user_ip;                         /* 56  rcx on SYSCALL */
    uint64_t user_sp;                         /* 64  */
    uint64_t user_flags;                      /* 72  r11 on SYSCALL */
    /* Callee-saved registers, appended in rev 3 so a fork/clone child resumes with the
     * parent's values. The entry stub pushes r15 first and rbx last (just before r11),
     * so these sit at higher addresses than user_flags. The stub restores them from the
     * frame on return, and ax_enter_user_frame() loads them for a child. */
    uint64_t rbx;                             /* 80  */
    uint64_t rbp;                             /* 88  */
    uint64_t r12;                             /* 96  */
    uint64_t r13;                             /* 104 */
    uint64_t r14;                             /* 112 */
    uint64_t r15;                             /* 120 */
} ax_syscall_frame_t;

/* ABI between the arch stub (asm) and C. Changing any of these means changing the stub too. */
_Static_assert(offsetof(ax_syscall_frame_t, nr) == 0, "frame.nr");
_Static_assert(offsetof(ax_syscall_frame_t, arg) == 8, "frame.arg");
_Static_assert(offsetof(ax_syscall_frame_t, user_ip) == 56, "frame.user_ip");
_Static_assert(offsetof(ax_syscall_frame_t, user_sp) == 64, "frame.user_sp");
_Static_assert(offsetof(ax_syscall_frame_t, user_flags) == 72, "frame.user_flags");
_Static_assert(offsetof(ax_syscall_frame_t, rbx) == 80, "frame.rbx");
_Static_assert(offsetof(ax_syscall_frame_t, rbp) == 88, "frame.rbp");
_Static_assert(offsetof(ax_syscall_frame_t, r12) == 96, "frame.r12");
_Static_assert(offsetof(ax_syscall_frame_t, r15) == 120, "frame.r15");
_Static_assert(sizeof(ax_syscall_frame_t) == 128, "frame size");

/* Handler: gets the raw argument array, returns ax_sysret_t. Must never trust args. */
typedef ax_sysret_t (*ax_syscall_fn)(const ax_syscall_frame_t *f);

/* One table entry. A NULL fn means ENOSYS. */
typedef struct ax_syscall_entry {
    ax_syscall_fn fn;
    const char   *name;     /* for logging and strace-like tracing; may be NULL */
    uint8_t       nargs;    /* 0..6, informational and for tracing */
    uint8_t       flags;    /* AX_SCF_* */
} ax_syscall_entry_t;

#define AX_SCF_NORETURN  0x01   /* exit-like: does not return to the stub */
#define AX_SCF_NATIVE    0x02   /* native Axiovarn syscall (AX_SYS_NATIVE_FIRST..AX_SYS_NATIVE_LAST) */

/*
 * Dispatcher. Called by the arch stub with interrupts as the arch decides.
 * Rules (normative):
 *  - nr is looked up in the Linux table if nr <= AX_SYS_LINUX_LAST, in the
 *    native table if AX_SYS_NATIVE_FIRST <= nr <= AX_SYS_NATIVE_LAST; anything
 *    else (512..4095, > AX_SYS_MAX, or a NULL fn) returns -AX_ENOSYS. The dispatcher MUST NOT panic or kill the task for an unknown nr.
 *  - Unknown numbers are logged once per number (rate limited) with the
 *    kernel log (ax/log.h) so the syscall inventory can find gaps.
 *  - The return value is written to the user's rax by the stub.
 */
ax_sysret_t ax_syscall_dispatch(ax_syscall_frame_t *f);
/* The dispatcher's last step on every handler result (TEMPORARY restart-code mapping, see dispatch.c). Exposed for the host test. */
ax_sysret_t ax_syscall_final_guard(uint64_t nr, ax_sysret_t r);

/* Register a handler. Returns 0 or -AX_EINVAL (nr not in either range) / -AX_EEXIST
 * (slot already taken). Intended for early init only; the table is read-only
 * afterwards. A statically initialised table is equally acceptable. */
int ax_syscall_register(uint64_t nr, const ax_syscall_entry_t *entry);

/* Lookup, mostly for tests. Returns NULL when nr has no handler. */
const ax_syscall_entry_t *ax_syscall_lookup(uint64_t nr);

/* ---- User memory access (normative rules in docs/SYSCALL-KERNEL.md) ---- */

/* Table sizes derived from W01's number space. */
#define AX_SYSCALL_LINUX_TABLE_SIZE  (AX_SYS_LINUX_LAST + 1)
#define AX_SYSCALL_NATIVE_TABLE_SIZE (AX_SYS_NATIVE_LAST - AX_SYS_NATIVE_FIRST + 1)

/* Highest user address + 1. Arch-defined; x86-64 canonical lower half. */
#ifndef AX_USER_TOP
#define AX_USER_TOP 0x0000800000000000ULL
#endif

/*
 * Range check only (no page-presence check): true iff [p, p+len) lies wholly
 * below AX_USER_TOP and p+len does not wrap. len 0 is valid for any p <= top.
 */
static inline int ax_user_range_ok(uint64_t p, uint64_t len)
{
    return ax_user_range_valid(p, len);   /* shared predicate, <ax/user_range.h> */
}

/*
 * Copy helpers. All return 0 on success or -AX_EFAULT. They must survive
 * unmapped pages inside a valid range (fault fixup), never sleep with locks
 * the page-fault path needs, and never read/write partially on a range failure.
 */
int ax_copy_from_user(void *dst, uint64_t user_src, size_t len);
int ax_copy_to_user(uint64_t user_dst, const void *src, size_t len);
/* Copies a NUL terminated string of at most max bytes including the NUL.
 * Returns length (excluding NUL) >= 0, -AX_EFAULT, or -AX_ENAMETOOLONG
 * (not truncated silently). */
int64_t ax_strncpy_from_user(char *dst, uint64_t user_src, size_t max);


/* ---- Backends (set once at init; keeps the dispatcher free of link deps) ----
 * Any NULL op makes the matching syscall return -AX_ENOSYS (or -AX_EBADF for
 * fd ops with no fd backend). Owners: console = L06/L07, proc = W11,
 * mm = L04, vfs = L07. All pointers handed to ops are KERNEL pointers except
 * those documented as user pointers (opaque uint64_t). */
/* Defined by the process model (W11, kernel/include/ax/proc.h): 4 x u64 {handler, flags, restorer, mask} = Linux sigaction for
 * rt_sigaction (32 bytes). The dispatcher only stages 32 bytes and passes the pointer; it never dereferences it. */
struct ax_proc_sigact;

typedef struct ax_syscall_ops {
    /* arch primitive with page-fault fixup (T006/W12). Copies n bytes between
     * kernel and user memory, range already validated. 0 or -AX_EFAULT. */
    int (*arch_copy_from_user)(void *kdst, uint64_t usrc, size_t n);
    int (*arch_copy_to_user)(uint64_t udst, const void *ksrc, size_t n);
    void (*unknown_syscall)(uint64_t nr);            /* optional log hook */
    int64_t (*console_write)(const void *buf, size_t n);   /* fd 1,2 */
    int64_t (*console_read)(void *buf, size_t n);          /* fd 0 */
    int64_t (*getpid)(void);
    void    (*exit)(int status, int whole_process);        /* does not return */
    int64_t (*fd_close)(int64_t fd);
    int64_t (*open)(const char *kpath, uint64_t flags, uint64_t mode);
    int64_t (*brk)(uint64_t addr);
    int64_t (*mmap)(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags,
                    int64_t fd, uint64_t off);
    int64_t (*fork)(const ax_syscall_frame_t *f);
    int64_t (*clone)(const ax_syscall_frame_t *f);
    int64_t (*execve)(const char *kpath, uint64_t uargv, uint64_t uenvp,
                      const ax_syscall_frame_t *f);
    /* wait4: backend blocks (sleep and retry on AX_PROC_BLOCK) and returns
     * pid reaped, 0 (WNOHANG) or -errno. *kstatus is set when pid > 0; the
     * dispatcher copies it to user space and zero-fills rusage. */
    int64_t (*wait4)(int64_t pid, int *kstatus, uint64_t options);
    int64_t (*getppid)(void);
    int64_t (*dup)(int64_t fd);
    int64_t (*dup2)(int64_t oldfd, int64_t newfd);
    /* Added in rev 2. */
    int64_t (*openat)(int64_t dirfd, const char *kpath, uint64_t flags, uint64_t mode);
    int64_t (*fstat)(int64_t fd, void *kstat, size_t size);   /* fills AX_STAT_SIZE bytes, Linux x86-64 struct stat layout */
    /* ioctl (everything except the console fast path while fds are unbound). kbuf is NOT a user address:
     *  - request needs data in and/or out (legacy table or _IOC dir/size bits): kbuf is a zeroed, 8-byte aligned
     *    KERNEL staging buffer of exactly that size, owned by the dispatcher. IN data was copied in before the call;
     *    OUT data is copied out after a result >= 0. A bad user range, NULL, or copy-in fault returns -EFAULT
     *    BEFORE this op runs; a copy-out fault returns -EFAULT after it ran (a prefix of the user buffer may have
     *    been written).
     *  - no-arg request (TIOCNOTTY, TIOCEXCL, TIOCNXCL, FIOCLEX, FIONCLEX): kbuf is NULL.
     *  - BY-VALUE request (TIOCSCTTY, TCSBRK, TCXONC, TCFLSH, TIOCSIG): kbuf is NOT a pointer, it is the integer
     *    argument cast to a pointer: (void *)(uintptr_t)value. Nothing is staged, copied or range checked.
     * Results below -4095 are replaced by -EINVAL. */
    int64_t (*ioctl)(int64_t fd, uint64_t cmd, void *kbuf);
    int (*console_winsize)(uint16_t *rows, uint16_t *cols);    /* optional; default 25x80 */
    int64_t (*mprotect)(uint64_t addr, uint64_t len, uint64_t prot);
    int64_t (*munmap)(uint64_t addr, uint64_t len);
    int (*set_fs_base)(uint64_t base);                         /* arch: write FS base MSR / save for context switch */
    uint64_t (*get_fs_base)(void);
    int64_t (*set_tid_address)(uint64_t uptr);                 /* returns tid; uptr range-checked, may be 0 */
    /* getrandom backend: the SAME contract as L16's `long ax_rng_getrandom(void *buf, size_t n, unsigned flags)`
     * (T020, kernel/include/ax/random.h), so boot code assigns `.random_fill = ax_rng_getrandom` once that header is in
     * main. The dispatcher passes its VALIDATED flags (a subset of NONBLOCK 1 | RANDOM 2 | INSECURE 4, never
     * RANDOM|INSECURE) unchanged, and calls with 1 <= n <= 256 only. Must return exactly n (bytes written) or -errno
     * (-AX_EAGAIN when not seeded and not INSECURE); any other return is treated as a backend bug (-AX_EINVAL).
     * Unseeded + INSECURE bytes are NOT cryptographically secure. */
    long (*random_fill)(void *buf, size_t n, unsigned flags);
    int64_t (*unlink)(const char *kpath);
    /* ---- rev 8: the dash `sh -c` set (signatures approved by L05) ----
     * fcntl: cmd is one of AX_F_DUPFD/GETFD/SETFD/GETFL/SETFL/DUPFD_CLOEXEC (others rejected -EINVAL by the
     * dispatcher); fd and a DUPFD min-fd are <= INT_MAX. Owner W11 (fd table) + L07 (ax_fd_get/set_flags). */
    int64_t (*fcntl)(int64_t fd, uint32_t cmd, uint64_t arg);
    /* getuid/geteuid/getgid/getegid: which = AX_ID_*. Owner W11 (p->cred). */
    int64_t (*getid)(int which);
    int64_t (*umask)(uint64_t mask);        /* mask already & 0777; returns the old mask */
    int64_t (*setuid)(uint64_t uid);        /* uid != 0xFFFFFFFF, low 32 bits */
    int64_t (*setgid)(uint64_t gid);
    /* stat/lstat/newfstatat: ONE backend (L07 ax_sys_fstatat). flags are checked to be a subset of
     * AX_AT_SYMLINK_NOFOLLOW | AX_AT_NO_AUTOMOUNT | AX_AT_EMPTY_PATH. kpath is "" only with AX_AT_EMPTY_PATH
     * (then it is fstat(dirfd)). Fills AX_STAT_SIZE bytes of Linux struct stat into kstat. */
    int64_t (*fstatat)(int64_t dirfd, const char *kpath, void *kstat, size_t size, int flags);
    /* getcwd: write the path into kbuf (at most size <= AX_PATH_MAX bytes) and return its length INCLUDING the
     * NUL, or -ERANGE if it does not fit. Owner W11/L07. */
    int64_t (*getcwd)(char *kbuf, size_t size);
    /* chdir: resolve kpath, require a directory with search permission, set the process cwd. */
    int64_t (*chdir)(const char *kpath);
    /* Real-fd I/O (L07 ax_sys_read/write/lseek/getdents64/mkdir behind W11's per-process ctx adapter).
     * kbuf is a kernel bounce buffer of at most AX_IO_CHUNK bytes; the dispatcher does the user copies.
     * fd_read/fd_write return bytes transferred or -errno; a short count ends the syscall's loop.
     * Console shortcut: while fds_bound == 0, fd 0 -> console_read and fd 1,2 -> console_write, and
     * every other fd goes to fd_read/fd_write (EBADF if the op is NULL). Once the fd table is bound
     * (fds_bound = 1) ALL fds including 0..2 go through fd_read/fd_write (NULL -> -ENOSYS) and the
     * console ops are not used by read/write/writev. */
    int fds_bound;
    int64_t (*fd_read)(int64_t fd, void *kbuf, size_t n);
    int64_t (*fd_write)(int64_t fd, const void *kbuf, size_t n);
    int64_t (*lseek)(int64_t fd, int64_t off, int whence);
    /* getdents64: fills up to count bytes of Linux dirent64 records into kbuf, returns bytes (0 = end). */
    int64_t (*getdents64)(int64_t fd, void *kbuf, size_t count);
    int64_t (*mkdir)(const char *kpath, uint64_t mode);
    /* reboot(2): dispatcher has validated both magics and that cmd is one of AX_REBOOT_CMD_{POWER_OFF,HALT,RESTART}.
     * how = AX_SHUTDOWN_*; status = low 32 bits of the 4th syscall argument, which Linux ignores for these
     * commands, so a test build may use it as the test verdict (see kernel/syscall/ops_test_shutdown.c);
     * a normal build must ignore it. Should not return on success. NO permission model exists yet: the
     * backend must refuse unprivileged callers once uids exist (-EPERM). NULL op -> -ENOSYS. */
    /* Process groups and sessions (T014, W11 adapters ax_proc_sys_*; NULL = -ENOSYS). The dispatcher passes ids SIGN-EXTENDED FROM
     * 32 BITS (C int) and has already rejected what Linux rejects before the lookup (PROBED, docs/SYSCALL-KERNEL.md section 28):
     * setpgid pid < 0 or pgid < 0 -> EINVAL; getpgid/getsid pid < 0 -> ESRCH. pid 0 means the caller. The backend owns existence and
     * permission (ESRCH, EPERM, EACCES). getpgid/getpgrp/getsid/setsid return the id (>= 0) or -errno; setpgid returns 0 or -errno;
     * any other result (positive from setpgid, < -4095) is a backend bug -> -EINVAL. */
    int64_t (*setpgid)(int64_t pid, int64_t pgid);
    int64_t (*getpgid)(int64_t pid);
    int64_t (*getpgrp)(void);
    int64_t (*setsid)(void);
    int64_t (*getsid)(int64_t pid);
    /* Signals to processes/threads (W11 adapters ax_proc_sys_kill/tkill/tgkill; NULL = -ENOSYS). Ids and sig are C ints (low 32 bits,
     * sign-extended). Already rejected by the dispatcher (PROBED): sig outside 0..64 -> EINVAL (sig 0 is the existence probe and
     * reaches the backend); kill pid INT_MIN -> ESRCH (so the backend never negates it); tkill tid <= 0 and tgkill tgid <= 0 or
     * tid <= 0 -> EINVAL. kill pid 0 / -1 / < -1 (groups, everybody) is the backend's. Returns 0 or -errno (a positive result or
     * one below -4095 is a backend bug -> -EINVAL). */
    int64_t (*kill)(int64_t pid, int64_t sig);
    int64_t (*tkill)(int64_t tid, int64_t sig);
    int64_t (*tgkill)(int64_t tgid, int64_t tid, int64_t sig);
    /* Signal dispositions and masks (W11 adapters ax_proc_sys_rt_sigaction / ax_proc_sys_rt_sigprocmask; NULL slot = the dispatcher's
     * own accept-and-ignore handlers, which the backend REPLACES completely when present). Staged by the dispatcher: sigsetsize != 8
     * -> EINVAL first (PROBED, even with NULL pointers); sig (C int, low 32 bits) outside 1..64 -> EINVAL; sig 9/19 with a new action
     * -> EINVAL; how (C int) outside 0..2 -> EINVAL only when a set is given; new action / set are copied in BEFORE the call (EFAULT,
     * the backend is not called); absent user pointers arrive as NULL; the old action / old set are copied out only after a
     * result of 0 (EFAULT on a bad old pointer is NOT rolled back: BELIEVED same as Linux, unprobed). The backend gets sigsetsize 8. */
    int64_t (*rt_sigaction)(int64_t sig, const struct ax_proc_sigact *knew, struct ax_proc_sigact *kold, uint64_t sigsetsize);
    int64_t (*rt_sigprocmask)(int64_t how, const uint64_t *kset, uint64_t *koldset, uint64_t sigsetsize);
    /* rt_sigsuspend (W11 ax_proc_sys_rt_sigsuspend; NULL = -ENOSYS). The dispatcher checks sigsetsize == 8 (EINVAL first, PROBED) and copies
     * the 8-byte mask in (EFAULT, also for a NULL pointer; PROBED bad pointer): the backend never sees a NULL or unreadable mask and
     * is called with sigsetsize 8. It blocks and returns -EINTR, or -ERESTARTNOHAND (-514) when a handler must run, which the final
     * guard turns into -EINTR until the delivery hook (T025 + W12 ax_user_regs) exists. The mask restore needs that hook:
     * this slot is only the entry point and cannot be tested end to end before it. */
    int64_t (*rt_sigsuspend)(const uint64_t *kmask, uint64_t sigsetsize);
    int64_t (*shutdown)(int how, int status);
    /* pipe/pipe2: backend (L07 VFS/pipe) creates the pipe in the calling process and writes the two fds
     * to kfds[0] (read end) and kfds[1] (write end); returns 0 or -errno (EMFILE, ENFILE, ENOMEM).
     * flags are already checked to be a subset of AX_O_CLOEXEC | AX_O_NONBLOCK | AX_O_DIRECT.
     * The dispatcher copies the fds to user space; if that copy faults it closes both fds through
     * ops->fd_close (when present) and returns -EFAULT. */
    int64_t (*pipe2)(int kfds[2], uint64_t flags);
    /* dup3(old, new, flags): flags is 0 or AX_O_CLOEXEC; old != new already checked. Optional:
     * if NULL, flags == 0 falls back to dup2, flags != 0 gives -ENOSYS. */
    int64_t (*dup3)(int64_t oldfd, int64_t newfd, uint64_t flags);
    /* native 4096 ax_procinfo (W01 DRAFT): dispatcher has checked flags == 0, after_pid fits u32 and the
     * user range is wholly below AX_USER_TOP; backend copies records with ax_copy_to_user. */
    int64_t (*procinfo)(uint32_t after_pid, uint64_t ubuf, uint64_t buf_bytes, uint64_t flags);
    int64_t (*readlinkat)(int64_t dirfd, const char *kpath, char *kbuf, size_t bufsiz);
} ax_syscall_ops_t;

#ifndef AX_O_DIRECT   /* W01 merge3 abi_types.h defines it (040000); merge2 does not */
#define AX_O_DIRECT   040000
#endif
#define AX_STAT_SIZE 144
/* fcntl commands and *at flags (Linux values); abi_types.h does not define them yet. */
#ifndef AX_F_DUPFD
#define AX_F_DUPFD 0
#define AX_F_GETFD 1
#define AX_F_SETFD 2
#define AX_F_GETFL 3
#define AX_F_SETFL 4
#define AX_F_DUPFD_CLOEXEC 1030
#endif
#ifndef AX_AT_SYMLINK_NOFOLLOW
#define AX_AT_SYMLINK_NOFOLLOW 0x100
#define AX_AT_NO_AUTOMOUNT     0x800
#define AX_AT_EMPTY_PATH       0x1000
#endif
/* ioctl request numbers not (yet) in abi_types.h; the values are Linux's. */
#ifndef AX_TCSBRK
#define AX_TCSBRK     0x5409
#endif
#ifndef AX_TCXONC
#define AX_TCXONC     0x540A
#endif
#ifndef AX_TCFLSH
#define AX_TCFLSH     0x540B
#endif
#ifndef AX_TIOCEXCL
#define AX_TIOCEXCL   0x540C
#endif
#ifndef AX_TIOCNXCL
#define AX_TIOCNXCL   0x540D
#endif
#ifndef AX_TIOCSCTTY
#define AX_TIOCSCTTY  0x540E
#endif
#ifndef AX_TIOCGPGRP
#define AX_TIOCGPGRP  0x540F
#endif
#ifndef AX_TIOCSPGRP
#define AX_TIOCSPGRP  0x5410
#endif
#ifndef AX_TIOCSTI
#define AX_TIOCSTI    0x5412
#endif
#ifndef AX_TIOCPKT
#define AX_TIOCPKT    0x5420
#endif
#ifndef AX_TIOCOUTQ
#define AX_TIOCOUTQ   0x5411
#endif
#ifndef AX_FIONREAD
#define AX_FIONREAD   0x541B
#endif
#ifndef AX_FIONBIO
#define AX_FIONBIO    0x5421
#endif
#ifndef AX_TIOCNOTTY
#define AX_TIOCNOTTY  0x5422
#endif
#ifndef AX_TIOCGSID
#define AX_TIOCGSID   0x5429
#endif
#ifndef AX_FIONCLEX
#define AX_FIONCLEX   0x5450
#endif
#ifndef AX_FIOCLEX
#define AX_FIOCLEX    0x5451
#endif
#ifndef AX_TIOCSIG
#define AX_TIOCSIG    0x40045436
#endif
enum { AX_ID_UID = 0, AX_ID_EUID = 1, AX_ID_GID = 2, AX_ID_EGID = 3 };
/* reboot(2) constants and AX_SYS_reboot come from W01: <ax/abi_types.h>, <ax/syscall.h>. */
enum { AX_SHUTDOWN_POWEROFF = 1, AX_SHUTDOWN_HALT = 2, AX_SHUTDOWN_RESTART = 3 };
/* Pure helper (test builds): isa-debug-exit value for a verdict: 0 -> 0x10 (pass), else 0x11 (fail). */
static inline int ax_test_debug_exit_value(int status) { return status == 0 ? 0x10 : 0x11; }            /* sizeof(struct stat) on Linux x86-64 */
#define AX_ARCH_SET_FS 0x1002
#define AX_ARCH_GET_FS 0x1003
/* getrandom flags: defined in abi_types.h after W01 merge8; these are the fallback until then (same values). */
#ifndef AX_GRND_NONBLOCK
#define AX_GRND_NONBLOCK 1
#endif
#ifndef AX_GRND_RANDOM
#define AX_GRND_RANDOM   2
#endif
#ifndef AX_GRND_INSECURE
#define AX_GRND_INSECURE 4
#endif
#ifndef AX_UNAME_RELEASE
#define AX_UNAME_RELEASE "0.0.0"
#endif
#ifndef AX_UNAME_VERSION
#define AX_UNAME_VERSION "axiovarn"
#endif

#define AX_IO_CHUNK   4096   /* bounce buffer size for read/write */

/* Install backends and the default handler table. Call once at boot. */
void ax_syscall_init(const ax_syscall_ops_t *ops);

/* ---- Minimal first handler set (T010) ----
 * Handlers are named ax_sys_<name>; their signature is ax_syscall_fn.
 * Implemented by T008 owners; declared here so the table can be built. */
ax_sysret_t ax_do_read(const ax_syscall_frame_t *f);       /* fd, buf, count */
ax_sysret_t ax_do_write(const ax_syscall_frame_t *f);      /* fd, buf, count */
ax_sysret_t ax_do_open(const ax_syscall_frame_t *f);       /* path, flags, mode */
ax_sysret_t ax_do_close(const ax_syscall_frame_t *f);      /* fd */
ax_sysret_t ax_do_mmap(const ax_syscall_frame_t *f);       /* addr, len, prot, flags, fd, off */
ax_sysret_t ax_do_brk(const ax_syscall_frame_t *f);        /* addr */
ax_sysret_t ax_do_clone(const ax_syscall_frame_t *f);      /* flags, stack, ptid, ctid, tls */
ax_sysret_t ax_do_fork(const ax_syscall_frame_t *f);       /* none */
ax_sysret_t ax_do_execve(const ax_syscall_frame_t *f);     /* path, argv, envp */
ax_sysret_t ax_do_exit(const ax_syscall_frame_t *f);       /* status; NORETURN */
ax_sysret_t ax_do_exit_group(const ax_syscall_frame_t *f); /* status; NORETURN */
ax_sysret_t ax_do_getpid(const ax_syscall_frame_t *f);     /* none */
ax_sysret_t ax_do_writev(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_unlink(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_procinfo(const ax_syscall_frame_t *f);   /* native AX_SYS_NATIVE_FIRST (4096) */
ax_sysret_t ax_do_pipe(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_pipe2(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_dup3(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_reboot(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_lseek(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getdents64(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_mkdir(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_fcntl(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getuid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_geteuid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getgid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getegid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_umask(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_setuid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_setgid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_stat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_lstat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_newfstatat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getcwd(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_chdir(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_vfork(const ax_syscall_frame_t *f);   /* == fork today, see docs/SYSCALL-KERNEL.md */
ax_sysret_t ax_do_getppid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_setpgid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getpgid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getpgrp(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_setsid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getsid(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_kill(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_tkill(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_tgkill(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_rt_sigsuspend(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_dup(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_dup2(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_openat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_fstat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_ioctl(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_mprotect(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_munmap(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_arch_prctl(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_set_tid_address(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_getrandom(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_readlinkat(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_uname(const ax_syscall_frame_t *f);
ax_sysret_t ax_do_rt_sigaction(const ax_syscall_frame_t *f);   /* STUB: accepts, delivers nothing */
ax_sysret_t ax_do_rt_sigprocmask(const ax_syscall_frame_t *f); /* STUB: accepts, masks nothing */
ax_sysret_t ax_do_wait4(const ax_syscall_frame_t *f);      /* pid, wstatus, options, rusage */

#ifdef __cplusplus
}
#endif
#endif /* AX_SYSCALL_DISPATCH_H */
