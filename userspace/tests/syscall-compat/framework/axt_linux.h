/* SPDX-License-Identifier: MIT */
/* STOPGAP: items missing from abi_types.h, owned by L05 once added; remove entries as they land.
 *
 * Linux x86-64 constants and structs the T014 syscall-compat tests need, MISSING FROM abi_types.h
 * (candidates for L05). Names follow abi_types.h style (AX_ prefix, ax_ structs) so the later switch
 * to <ax/abi_types.h> is a search and replace. Values are Linux x86-64 and are checked against the
 * host headers by check-linux.sh (HOST-TOOL). Every item is guarded (#ifndef per macro, a marker macro
 * per struct) so it stays harmless when L05 later adds it to abi_types.h; then delete it here.
 * Only what abi_types.h still lacks is listed (checked against main 22f2b6b6 era abi_types.h).
 * Include after axt.h (or alone; it needs only <stdint.h>). */
#ifndef AXT_LINUX_H
#define AXT_LINUX_H
#include <stdint.h>
#include <ax/abi_types.h>   /* everything abi_types.h provides (pollfd, CLOCK_*, SA_*, ...) comes from there */

/* ---- MISSING FROM abi_types.h: clocks (clock_gettime/getres/nanosleep) ---- */
#ifndef AX_TIMER_ABSTIME
#define AX_TIMER_ABSTIME 1
#endif

/* ---- MISSING FROM abi_types.h: wait status decoding (wait4) ---- */
#ifndef AX_WIFEXITED
#define AX_WIFEXITED(s) (((s) & 0x7f) == 0)
#endif
#ifndef AX_WEXITSTATUS
#define AX_WEXITSTATUS(s) (((s) >> 8) & 0xff)
#endif
#ifndef AX_WIFSIGNALED
#define AX_WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#endif
#ifndef AX_WTERMSIG
#define AX_WTERMSIG(s) ((s) & 0x7f)
#endif
#ifndef AX_WIFSTOPPED
#define AX_WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#endif
#ifndef AX_WSTOPSIG
#define AX_WSTOPSIG(s) (((s) >> 8) & 0xff)
#endif
#ifndef AX_WCOREDUMP
#define AX_WCOREDUMP(s) ((s) & 0x80)
#endif

/* ---- MISSING FROM abi_types.h: mmap / mremap / madvise extras ---- */
#ifndef AX_MAP_GROWSDOWN
#define AX_MAP_GROWSDOWN 0x0100
#endif
#ifndef AX_MAP_NORESERVE
#define AX_MAP_NORESERVE 0x4000
#endif
#ifndef AX_MAP_POPULATE
#define AX_MAP_POPULATE 0x8000
#endif
#ifndef AX_MAP_STACK
#define AX_MAP_STACK 0x20000
#endif

/* ---- MISSING FROM abi_types.h: open/fcntl/lseek/access/at/flock extras ---- */
#ifndef AX_F_DUPFD
#define AX_F_DUPFD 0
#endif
#ifndef AX_F_GETFD
#define AX_F_GETFD 1
#endif
#ifndef AX_F_SETFD
#define AX_F_SETFD 2
#endif
#ifndef AX_F_GETFL
#define AX_F_GETFL 3
#endif
#ifndef AX_F_SETFL
#define AX_F_SETFL 4
#endif
#ifndef AX_F_DUPFD_CLOEXEC
#define AX_F_DUPFD_CLOEXEC 1030
#endif
#ifndef AX_FD_CLOEXEC
#define AX_FD_CLOEXEC 1
#endif
#ifndef AX_F_OK
#define AX_F_OK 0
#endif
#ifndef AX_R_OK
#define AX_R_OK 4
#endif
#ifndef AX_W_OK
#define AX_W_OK 2
#endif
#ifndef AX_X_OK
#define AX_X_OK 1
#endif
#ifndef AX_AT_EMPTY_PATH
#define AX_AT_EMPTY_PATH 0x1000
#endif
#ifndef AX_AT_SYMLINK_NOFOLLOW
#define AX_AT_SYMLINK_NOFOLLOW 0x100
#endif
#ifndef AX_AT_REMOVEDIR
#define AX_AT_REMOVEDIR 0x200
#endif
#ifndef AX_LOCK_SH
#define AX_LOCK_SH 1
#endif
#ifndef AX_LOCK_EX
#define AX_LOCK_EX 2
#endif
#ifndef AX_LOCK_NB
#define AX_LOCK_NB 4
#endif
#ifndef AX_LOCK_UN
#define AX_LOCK_UN 8
#endif

/* ---- MISSING FROM abi_types.h: getdents64 d_type values ---- */
#ifndef AX_DT_UNKNOWN
#define AX_DT_UNKNOWN 0
#endif
#ifndef AX_DT_FIFO
#define AX_DT_FIFO 1
#endif
#ifndef AX_DT_CHR
#define AX_DT_CHR 2
#endif
#ifndef AX_DT_DIR
#define AX_DT_DIR 4
#endif
#ifndef AX_DT_BLK
#define AX_DT_BLK 6
#endif
#ifndef AX_DT_REG
#define AX_DT_REG 8
#endif
#ifndef AX_DT_LNK
#define AX_DT_LNK 10
#endif
#ifndef AX_DT_SOCK
#define AX_DT_SOCK 12
#endif

/* ---- MISSING FROM abi_types.h: clone / futex / arch_prctl ---- */
#ifndef AX_CLONE_VM
#define AX_CLONE_VM 0x00000100
#endif
#ifndef AX_CLONE_FS
#define AX_CLONE_FS 0x00000200
#endif
#ifndef AX_CLONE_FILES
#define AX_CLONE_FILES 0x00000400
#endif
#ifndef AX_CLONE_SIGHAND
#define AX_CLONE_SIGHAND 0x00000800
#endif
#ifndef AX_CLONE_THREAD
#define AX_CLONE_THREAD 0x00010000
#endif
#ifndef AX_CLONE_SETTLS
#define AX_CLONE_SETTLS 0x00080000
#endif
#ifndef AX_CLONE_PARENT_SETTID
#define AX_CLONE_PARENT_SETTID 0x00100000
#endif
#ifndef AX_CLONE_CHILD_CLEARTID
#define AX_CLONE_CHILD_CLEARTID 0x00200000
#endif
#ifndef AX_CLONE_CHILD_SETTID
#define AX_CLONE_CHILD_SETTID 0x01000000
#endif
#ifndef AX_FUTEX_WAIT
#define AX_FUTEX_WAIT 0
#endif
#ifndef AX_FUTEX_WAKE
#define AX_FUTEX_WAKE 1
#endif
#ifndef AX_FUTEX_PRIVATE_FLAG
#define AX_FUTEX_PRIVATE_FLAG 128
#endif
#ifndef AX_ARCH_SET_FS
#define AX_ARCH_SET_FS 0x1002
#endif
#ifndef AX_ARCH_GET_FS
#define AX_ARCH_GET_FS 0x1003
#endif

/* ---- MISSING FROM abi_types.h: rlimit ---- */
#ifndef AXT_HAVE_AX_RLIMIT
#define AXT_HAVE_AX_RLIMIT 1   /* STOPGAP marker: delete with the struct when abi_types.h gets struct ax_rlimit */
struct ax_rlimit { uint64_t rlim_cur, rlim_max; };
_Static_assert(sizeof(struct ax_rlimit) == 16, "rlimit");
#endif
#ifndef AX_RLIMIT_CPU
#define AX_RLIMIT_CPU 0
#endif
#ifndef AX_RLIMIT_FSIZE
#define AX_RLIMIT_FSIZE 1
#endif
#ifndef AX_RLIMIT_DATA
#define AX_RLIMIT_DATA 2
#endif
#ifndef AX_RLIMIT_STACK
#define AX_RLIMIT_STACK 3
#endif
#ifndef AX_RLIMIT_CORE
#define AX_RLIMIT_CORE 4
#endif
#ifndef AX_RLIMIT_NOFILE
#define AX_RLIMIT_NOFILE 7
#endif
#ifndef AX_RLIMIT_AS
#define AX_RLIMIT_AS 9
#endif

/* ---- MISSING FROM abi_types.h: times() ---- */
#ifndef AXT_HAVE_AX_TMS
#define AXT_HAVE_AX_TMS 1   /* STOPGAP marker, as above */
struct ax_tms { int64_t tms_utime, tms_stime, tms_cutime, tms_cstime; };
_Static_assert(sizeof(struct ax_tms) == 32, "tms");
#endif

#endif /* AXT_LINUX_H */
