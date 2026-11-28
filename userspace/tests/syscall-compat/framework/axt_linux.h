/* SPDX-License-Identifier: MIT */
/* STOPGAP: items missing from abi_types.h, owned by L05 once added; remove entries as they land.
 *
 * Linux x86-64 constants and structs the T014 syscall-compat tests need, MISSING FROM abi_types.h
 * (candidates for L05). Names follow abi_types.h style (AX_ prefix, ax_ structs) so the later switch
 * to <ax/abi_types.h> is a search and replace. Values are Linux x86-64 and are checked against the
 * host uapi/libc headers by check-linux.sh (HOST-TOOL). Every `#define AX_NAME value` line below is
 * compared with the host's NAME automatically; keep one define per line. When L05 adds an item to
 * abi_types.h, delete it here (a duplicate struct would not compile, duplicate macros with identical
 * values are legal). Include after axt.h (or alone; it only needs <stdint.h>). */
#ifndef AXT_LINUX_H
#define AXT_LINUX_H
#include <stdint.h>
#include <ax/abi_types.h>

/* ---- MISSING FROM abi_types.h: clocks (clock_gettime/getres/nanosleep) ---- */
#define AX_CLOCK_REALTIME 0
#define AX_CLOCK_MONOTONIC 1
#define AX_CLOCK_PROCESS_CPUTIME_ID 2
#define AX_CLOCK_THREAD_CPUTIME_ID 3
#define AX_CLOCK_MONOTONIC_RAW 4
#define AX_CLOCK_REALTIME_COARSE 5
#define AX_CLOCK_MONOTONIC_COARSE 6
#define AX_CLOCK_BOOTTIME 7
#define AX_TIMER_ABSTIME 1

/* ---- MISSING FROM abi_types.h: poll / select ---- */
struct ax_pollfd { int32_t fd; int16_t events; int16_t revents; };
#define AX_POLLIN 0x1
#define AX_POLLPRI 0x2
#define AX_POLLOUT 0x4
#define AX_POLLERR 0x8
#define AX_POLLHUP 0x10
#define AX_POLLNVAL 0x20
#define AX_FD_SETSIZE 1024
typedef struct { uint64_t fds_bits[AX_FD_SETSIZE / 64]; } ax_fd_set; /* bit n: word n/64, bit n%64 */

/* ---- MISSING FROM abi_types.h: getrusage ---- */
struct ax_rusage {
    struct ax_timeval ru_utime, ru_stime;
    int64_t ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap,
            ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};
#define AX_RUSAGE_SELF 0
#define AX_RUSAGE_CHILDREN (-1)
#define AX_RUSAGE_THREAD 1

/* ---- MISSING FROM abi_types.h: getrandom ---- */
#define AX_GRND_NONBLOCK 1
#define AX_GRND_RANDOM 2
#define AX_GRND_INSECURE 4

/* ---- MISSING FROM abi_types.h: signal numbers, sigaction flags, sigprocmask how ---- */
#define AX_SIGHUP 1
#define AX_SIGINT 2
#define AX_SIGQUIT 3
#define AX_SIGILL 4
#define AX_SIGTRAP 5
#define AX_SIGABRT 6
#define AX_SIGBUS 7
#define AX_SIGFPE 8
#define AX_SIGKILL 9
#define AX_SIGUSR1 10
#define AX_SIGSEGV 11
#define AX_SIGUSR2 12
#define AX_SIGPIPE 13
#define AX_SIGALRM 14
#define AX_SIGTERM 15
#define AX_SIGCHLD 17
#define AX_SIGCONT 18
#define AX_SIGSTOP 19
#define AX_SIGTSTP 20
#define AX_SIGTTIN 21
#define AX_SIGTTOU 22
#define AX_SA_NOCLDSTOP 0x00000001
#define AX_SA_SIGINFO 0x00000004
#define AX_SA_ONSTACK 0x08000000
#define AX_SA_RESTART 0x10000000
#define AX_SA_NODEFER 0x40000000
#define AX_SA_RESETHAND 0x80000000u
#define AX_SA_RESTORER 0x04000000
#define AX_SIG_BLOCK 0
#define AX_SIG_UNBLOCK 1
#define AX_SIG_SETMASK 2

/* ---- MISSING FROM abi_types.h: wait status decoding (wait4) ---- */
#define AX_WIFEXITED(s) (((s) & 0x7f) == 0)
#define AX_WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define AX_WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define AX_WTERMSIG(s) ((s) & 0x7f)
#define AX_WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define AX_WSTOPSIG(s) (((s) >> 8) & 0xff)
#define AX_WCOREDUMP(s) ((s) & 0x80)

/* ---- MISSING FROM abi_types.h: mmap / mremap / madvise extras ---- */
#define AX_MAP_GROWSDOWN 0x0100
#define AX_MAP_NORESERVE 0x4000
#define AX_MAP_POPULATE 0x8000
#define AX_MAP_STACK 0x20000
#define AX_MAP_FIXED_NOREPLACE 0x100000
#define AX_MREMAP_MAYMOVE 1
#define AX_MREMAP_FIXED 2
#define AX_MADV_NORMAL 0
#define AX_MADV_RANDOM 1
#define AX_MADV_SEQUENTIAL 2
#define AX_MADV_WILLNEED 3
#define AX_MADV_DONTNEED 4

/* ---- MISSING FROM abi_types.h: open/fcntl/lseek/access/at/flock extras ---- */
#define AX_O_NOCTTY 0400
#define AX_O_NOFOLLOW 0400000
#define AX_O_DSYNC 010000
#define AX_O_SYNC 04010000
#define AX_F_DUPFD 0
#define AX_F_GETFD 1
#define AX_F_SETFD 2
#define AX_F_GETFL 3
#define AX_F_SETFL 4
#define AX_F_DUPFD_CLOEXEC 1030
#define AX_FD_CLOEXEC 1
#define AX_SEEK_SET 0
#define AX_SEEK_CUR 1
#define AX_SEEK_END 2
#define AX_F_OK 0
#define AX_R_OK 4
#define AX_W_OK 2
#define AX_X_OK 1
#define AX_AT_SYMLINK_NOFOLLOW 0x100
#define AX_AT_REMOVEDIR 0x200
#define AX_LOCK_SH 1
#define AX_LOCK_EX 2
#define AX_LOCK_NB 4
#define AX_LOCK_UN 8

/* ---- MISSING FROM abi_types.h: clone / futex / arch_prctl ---- */
#define AX_CLONE_VM 0x00000100
#define AX_CLONE_FS 0x00000200
#define AX_CLONE_FILES 0x00000400
#define AX_CLONE_SIGHAND 0x00000800
#define AX_CLONE_THREAD 0x00010000
#define AX_CLONE_SETTLS 0x00080000
#define AX_CLONE_PARENT_SETTID 0x00100000
#define AX_CLONE_CHILD_CLEARTID 0x00200000
#define AX_CLONE_CHILD_SETTID 0x01000000
#define AX_FUTEX_WAIT 0
#define AX_FUTEX_WAKE 1
#define AX_FUTEX_PRIVATE_FLAG 128
#define AX_ARCH_SET_FS 0x1002
#define AX_ARCH_GET_FS 0x1003

/* ---- MISSING FROM abi_types.h: rlimit ---- */
struct ax_rlimit { uint64_t rlim_cur, rlim_max; };
#define AX_RLIMIT_CPU 0
#define AX_RLIMIT_FSIZE 1
#define AX_RLIMIT_DATA 2
#define AX_RLIMIT_STACK 3
#define AX_RLIMIT_CORE 4
#define AX_RLIMIT_NOFILE 7
#define AX_RLIMIT_AS 9

/* ---- MISSING FROM abi_types.h: times() ---- */
struct ax_tms { int64_t tms_utime, tms_stime, tms_cutime, tms_cstime; };

_Static_assert(sizeof(struct ax_pollfd) == 8, "pollfd");
_Static_assert(sizeof(ax_fd_set) == 128, "fd_set");
_Static_assert(sizeof(struct ax_rusage) == 144, "rusage");
_Static_assert(sizeof(struct ax_rlimit) == 16, "rlimit");
_Static_assert(sizeof(struct ax_tms) == 32, "tms");
#endif /* AXT_LINUX_H */
