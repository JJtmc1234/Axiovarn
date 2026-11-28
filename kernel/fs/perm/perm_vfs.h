/* SPDX-License-Identifier: GPL-3.0-only */
/* perm_vfs.h - glue between the perm core and <axfs/vfs.h>. Callers (syscall/path layer)
 * use these when acting for a non-root caller. The perm core (perm.h) stays VFS-free. */
#ifndef AXFS_PERM_VFS_H
#define AXFS_PERM_VFS_H
#include <axfs/vfs.h>
#include "perm.h"

void ax_perm_attr_of(const ax_inode *ino, ax_perm_attr *out);
int  ax_perm_inode_check(const ax_cred *c, const ax_inode *ino, uint32_t want);
int  ax_perm_inode_lookup(const ax_cred *c, const ax_inode *dir);   /* search permission */
/* Create a file/dir/symlink in dir as c: needs w+x on dir; the new object gets c's uid and
 * the gid rules of ax_perm_new_attr (setgid dir inheritance) and umask applied. */
int  ax_perm_create(const ax_cred *c, ax_dentry *dir, const char *name, uint32_t mode,
                    uint32_t umask, ax_dentry **out);
int  ax_perm_mkdir(const ax_cred *c, ax_dentry *dir, const char *name, uint32_t mode,
                   uint32_t umask, ax_dentry **out);
/* unlink/rmdir name from dir as c (w+x on dir, sticky-bit rule). */
int  ax_perm_unlink(const ax_cred *c, ax_dentry *dir, const char *name);
/* Read/write with a permission check, then clear setuid/setgid after a successful write by
 * an unprivileged caller. Returns byte count or negative AX_E*. */
int64_t ax_perm_read(const ax_cred *c, ax_inode *ino, uint64_t off, void *buf, size_t n);
int64_t ax_perm_write(const ax_cred *c, ax_inode *ino, uint64_t off, const void *buf, size_t n);
/* chmod/chown/utimes policy then ax_vfs_setattr. Mode changes by a non-group member lose
 * setgid; chown by an unprivileged caller clears suid/sgid. */
int  ax_perm_setattr(const ax_cred *c, ax_inode *ino, const ax_setattr *attr);
/* Exec permission for a regular file (x bit rule). */
int  ax_perm_may_exec(const ax_cred *c, const ax_inode *ino);
#endif
