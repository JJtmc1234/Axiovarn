/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * VFS glue for the lock manager (Owner: L07-W04). Connects lock.h to W01's descriptor layer:
 * installs the close/exit hooks so locks are released at the right moments, and offers
 * descriptor level entry points for the flock and fcntl syscalls.
 *
 * Owners: POSIX locks belong to the process = ax_fdtable_owner(table), which the process layer
 * must set (ax_fdtable_set_owner) to a unique id and give a forked child its own id. flock locks
 * belong to the open file description = the ax_file pointer, so dup and fork share them.
 * Release rules (the Unix ones):
 *   - any close of ANY descriptor of the file by a process drops all of that process's POSIX locks
 *     on the file (even if the lock was taken through another descriptor);
 *   - the last close of an open file description drops its flock locks;
 *   - ax_fd_exit drops every POSIX lock of the process.
 * Locks are keyed by (superblock dev, inode number). The hook slot in the VFS is global: one
 * lock manager per kernel.
 */
#ifndef AXFS_LOCK_VFS_H
#define AXFS_LOCK_VFS_H

#include "lock.h"

/* Registers the close/exit hooks for m (replaces any earlier hooks). */
int lock_vfs_install(lockmgr *m);
void lock_vfs_uninstall(void);

/* flock(fd, op): op = AX_LOCK_SH | AX_LOCK_EX | AX_LOCK_UN, optionally | AX_LOCK_NB. */
int lock_vfs_flock(lockmgr *m, ax_fdtable *t, int fd, int op);

/* fcntl(F_SETLK/F_SETLKW/F_GETLK): type LK_RD/LK_WR/LK_UN, start already absolute (the caller
 * resolved whence), len 0 = to EOF. wait != 0 is F_SETLKW. */
int lock_vfs_posix_set(lockmgr *m, ax_fdtable *t, int fd, int type, uint64_t start, uint64_t len,
                       int wait);
int lock_vfs_posix_get(lockmgr *m, ax_fdtable *t, int fd, int type, uint64_t start, uint64_t len,
                       lock_info *out);

#endif
