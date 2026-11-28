/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Axiovarn advisory file locks: flock(2) whole-file locks and POSIX fcntl byte-range locks.
 * Owner: L07-W04. Freestanding C. Blocking goes through ax_wait_until/ax_wake (axfs/wait.h).
 *
 * A lock manager (one per kernel, or one per test) keeps a lock list per file, where a file is
 * identified by (dev, ino) so it works for every filesystem. Two independent namespaces, as on
 * Unix: FLOCK locks (owner = open file description) and POSIX locks (owner = process); they never
 * conflict with each other.
 *
 * POSIX rules implemented: read locks share, write locks are exclusive; locks of one owner never
 * conflict with each other and are kept normalized (adjacent or overlapping locks of the same
 * type are merged, a lock partly unlocked or re-typed is split); len == 0 means "to end of file
 * and beyond"; F_GETLK reports the first (lowest start) conflicting lock; blocking requests are
 * checked for deadlock against everyone currently waiting and fail with -AX_EDEADLK instead of
 * sleeping into a cycle. Failure leaves the lock table unchanged (allocation is done up front).
 *
 * flock rules: LOCK_SH / LOCK_EX / LOCK_UN, optional LOCK_NB. A conversion (SH <-> EX) is atomic
 * when it can be granted at once; if a non-blocking conversion fails the old lock is KEPT.
 * (POSIX permits either behaviour.) A blocking conversion waits while still holding the old lock,
 * so two holders both upgrading is a deadlock and is reported as one.
 *
 * Release hooks the VFS/process layer must call:
 *   - POSIX: lock_release_owner_file() when the process closes ANY descriptor of the file, and
 *     lock_release_owner() at process exit. (Unix semantics: close drops all of the process's
 *     locks on that file.)
 *   - FLOCK: lock_release_owner_file() with LOCK_CLASS_FLOCK when the open file description is
 *     freed (last descriptor closed), and lock_release_owner() likewise.
 * No locking inside the manager yet (single threaded host tests); see the VFS locking plan.
 */
#ifndef AXFS_LOCK_H
#define AXFS_LOCK_H

#include <stdint.h>
#include <stddef.h>
#include <axfs/vfs.h>
#include <axfs/wait.h>

/* AX_EDEADLK, AX_ENOLCK, AX_EAGAIN, AX_EINTR come from <ax/syscall.h> via axfs/vfs.h. */

#define LOCK_CLASS_POSIX 0
#define LOCK_CLASS_FLOCK 1

/* lock types (fcntl F_RDLCK/F_WRLCK/F_UNLCK have different numbers; the syscall layer maps) */
#define LK_RD 1
#define LK_WR 2
#define LK_UN 3

/* flock operations, Linux values */
#define AX_LOCK_SH 1
#define AX_LOCK_EX 2
#define AX_LOCK_NB 4
#define AX_LOCK_UN 8

#define LOCK_EOF UINT64_MAX   /* end value meaning "through end of file" */

typedef struct lockmgr lockmgr;

typedef struct lock_info {
    uint64_t owner;
    int type;                 /* LK_RD / LK_WR, or LK_UN when nothing conflicts */
    uint64_t start, end;      /* inclusive; end == LOCK_EOF for "to EOF" */
} lock_info;

lockmgr *lockmgr_new(void);
void lockmgr_free(lockmgr *m);   /* drops everything; no one may be waiting */

/* POSIX byte-range lock. type LK_RD/LK_WR/LK_UN. len == 0: to EOF. wait != 0: F_SETLKW.
 * Returns 0, -AX_EAGAIN (conflict, nonblocking), -AX_EDEADLK, -AX_EINTR, -AX_EINVAL (bad type,
 * or start+len overflows), -AX_ENOMEM. */
int lock_posix_set(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner,
                   int type, uint64_t start, uint64_t len, int wait);

/* F_GETLK: fills *out with the first conflicting lock held by another owner, or type == LK_UN. */
int lock_posix_get(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner,
                   int type, uint64_t start, uint64_t len, lock_info *out);

/* flock(2). op = AX_LOCK_SH | AX_LOCK_EX | AX_LOCK_UN, optionally | AX_LOCK_NB.
 * owner identifies the open file description. */
int lock_flock(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int op);

/* Drop every lock of owner in class cls on one file / on all files. Wakes waiters. */
void lock_release_owner_file(lockmgr *m, uint64_t dev, uint64_t ino, uint64_t owner, int cls);
void lock_release_owner(lockmgr *m, uint64_t owner, int cls);

/* Diagnostics for tests. */
size_t lockmgr_lock_count(lockmgr *m);    /* total lock records */
size_t lockmgr_file_count(lockmgr *m);    /* files that have locks */
size_t lockmgr_waiter_count(lockmgr *m);

#endif
