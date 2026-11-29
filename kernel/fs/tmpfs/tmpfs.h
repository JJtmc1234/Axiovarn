/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Axiovarn tmpfs: in-memory filesystem. Freestanding C (only <stddef.h>/<stdint.h>).
 *
 * Owner: L07-W04. Written against the T009 plan sketch because vfs.h had not landed yet.
 * Everything VFS-specific is isolated in tmpfs_vfs.c; this header is the filesystem's own API.
 *
 * Conventions:
 *  - Errors are negative errno values (TMPFS_E*), matching the plan's "negative errno style".
 *  - Allocation goes through ax_alloc/ax_free, which the embedder provides.
 *  - Nodes returned through out-parameters carry one reference; drop it with tmpfs_release().
 *    A node is freed when it has no links and no references.
 *  - Timestamps come from ax_time_now(): create sets all three, data changes set mtime+ctime,
 *    link/unlink/rename/chmod/chown set ctime, directory changes set the directory mtime+ctime.
 *  - Space accounting counts file data pages only, not metadata.
 *  - statfs (tmpfs_vfs.c): with a size= limit the block count is the limit and free = limit - used
 *    pages (enforced: writes and fallocate return ENOSPC). WITHOUT a size= limit nothing is
 *    enforced; the reported numbers are used pages plus a fixed 1 TiB of free blocks and 1 Mi free
 *    inodes. (With nr_inodes=N the inode count IS enforced: -ENOSPC past N.) That "free" space is REPORTED, NOT ENFORCED: it exists only so df and friends print
 *    sane figures, and a write can still fail with ENOMEM when real memory runs out.
 */
#ifndef AXFS_TMPFS_H
#define AXFS_TMPFS_H

#include <stddef.h>
#include <stdint.h>

#include <ax/alloc.h>     /* ax_alloc (zeroed, may return NULL), ax_free (NULL-safe) */
#include <ax/time_now.h>  /* ax_time_now(): seconds since the epoch, 0 if no clock yet */

#define TMPFS_EPERM        1
#define TMPFS_ENOENT       2
#define TMPFS_ENOMEM      12
#define TMPFS_EEXIST      17
#define TMPFS_EXDEV       18
#define TMPFS_ENOTDIR     20
#define TMPFS_EISDIR      21
#define TMPFS_EINVAL      22
#define TMPFS_EFBIG       27
#define TMPFS_ENOSPC      28
#define TMPFS_EMLINK      31
#define TMPFS_ENAMETOOLONG 36
#define TMPFS_ENOSYS      38
#define TMPFS_ENOTEMPTY   39

#define TMPFS_NAME_MAX   255
#define TMPFS_PAGE_SIZE 4096
#define TMPFS_LINK_MAX  65000u
#define TMPFS_SYMLINK_MAX 4095

/* Mode type bits, same values as POSIX S_IF*. */
#define TMPFS_S_IFMT  0170000u
#define TMPFS_S_IFDIR 0040000u
#define TMPFS_S_IFREG 0100000u
#define TMPFS_S_IFLNK 0120000u
#define TMPFS_S_IFCHR 0020000u
#define TMPFS_S_IFBLK 0060000u
#define TMPFS_S_IFIFO 0010000u
#define TMPFS_S_IFSOCK 0140000u

typedef struct tmpfs_fs tmpfs_fs;
typedef struct tmpfs_node tmpfs_node;

typedef struct tmpfs_stat {
    uint64_t ino;
    uint32_t mode;   /* type bits | permission bits */
    uint32_t nlink;
    uint32_t uid, gid;
    uint64_t size;
    uint64_t blocks; /* allocated 4 KiB pages */
    uint64_t atime, mtime, ctime;
    uint64_t rdev;   /* device number of CHR/BLK nodes, else 0 */
} tmpfs_statbuf;

typedef struct tmpfs_dirent {
    uint64_t ino;
    uint32_t type;   /* TMPFS_S_IFDIR / REG / LNK */
    char name[TMPFS_NAME_MAX + 1];
} tmpfs_dirent;

/* max_bytes == 0 means unlimited. Root directory is mode 0755 (given perm bits). */
int tmpfs_create_fs(uint64_t max_bytes, tmpfs_fs **out);
/* Frees every node, including ones still referenced (caller promises no users remain). */
void tmpfs_destroy_fs(tmpfs_fs *fs);
tmpfs_node *tmpfs_root(tmpfs_fs *fs); /* borrowed, no new reference */

void tmpfs_hold(tmpfs_node *n);
void tmpfs_release(tmpfs_node *n);

int tmpfs_lookup(tmpfs_node *dir, const char *name, tmpfs_node **out);
int tmpfs_create(tmpfs_node *dir, const char *name, uint32_t perm, tmpfs_node **out);
int tmpfs_mkdir(tmpfs_node *dir, const char *name, uint32_t perm, tmpfs_node **out);
int tmpfs_symlink(tmpfs_node *dir, const char *name, const char *target, tmpfs_node **out);
/* mknod: mode = type bits | permission bits. Type CHR/BLK (rdev stored), FIFO/SOCK (rdev 0) or
 * REG (same as create). Anything else is -TMPFS_EINVAL. The node has no data of its own: tmpfs
 * only keeps its name, mode and rdev; the device or FIFO provider handles I/O. */
int tmpfs_mknod(tmpfs_node *dir, const char *name, uint32_t mode, uint64_t rdev, tmpfs_node **out);
int tmpfs_link(tmpfs_node *dir, const char *name, tmpfs_node *target);
int tmpfs_unlink(tmpfs_node *dir, const char *name);
int tmpfs_rmdir(tmpfs_node *dir, const char *name);
int tmpfs_rename(tmpfs_node *olddir, const char *oldname, tmpfs_node *newdir, const char *newname);

/* read/write return bytes transferred (>= 0) or a negative error. */
int64_t tmpfs_read(tmpfs_node *n, uint64_t off, void *buf, size_t len);
int64_t tmpfs_write(tmpfs_node *n, uint64_t off, const void *buf, size_t len);
int tmpfs_truncate(tmpfs_node *n, uint64_t size);
/* Allocate (zero filled) the pages covering [off, off+len); grows the size to off+len unless
 * keep_size.  All or nothing: -TMPFS_ENOSPC against the size= limit, -TMPFS_ENOMEM, -TMPFS_EINVAL
 * for len == 0, -TMPFS_EFBIG, -TMPFS_EISDIR style errors as for write. */
int tmpfs_fallocate(tmpfs_node *n, int keep_size, uint64_t off, uint64_t len);

/* readdir: *cookie starts at 0. Returns 1 and fills *out, or 0 at end, or negative error.
 * Yields "." and ".." first. Cookies stay valid across unlink/rename of other entries. */
int tmpfs_readdir(tmpfs_node *dir, uint64_t *cookie, tmpfs_dirent *out);
/* Returns link target length (not NUL terminated, truncated to len) or negative error. */
int tmpfs_readlink(tmpfs_node *n, char *buf, size_t len);
int tmpfs_stat(tmpfs_node *n, tmpfs_statbuf *st);
int tmpfs_chmod(tmpfs_node *n, uint32_t perm);
int tmpfs_chown(tmpfs_node *n, uint32_t uid, uint32_t gid);
/* Set atime and/or mtime (flags: 1 = set atime, 2 = set mtime); always stamps ctime. */
int tmpfs_utimes(tmpfs_node *n, unsigned flags, uint64_t atime, uint64_t mtime);

/* One opaque back-pointer per node, owned by the VFS adapter (tmpfs_vfs.c). */
void *tmpfs_node_vnode(tmpfs_node *n);
void tmpfs_node_set_vnode(tmpfs_node *n, void *vnode);

/* Counters for tests: live node count and used data pages. */
uint64_t tmpfs_node_count(tmpfs_fs *fs);
uint64_t tmpfs_used_pages(tmpfs_fs *fs);
uint64_t tmpfs_max_pages(tmpfs_fs *fs);   /* 0 = unlimited */
uint64_t tmpfs_max_inodes(tmpfs_fs *fs);  /* 0 = unlimited */
/* Like tmpfs_create_fs with an inode limit (nr_inodes=): creating a node past it is -TMPFS_ENOSPC. The root
 * and unlinked-but-still-open nodes count. */
int tmpfs_create_fs_ex(uint64_t max_bytes, uint64_t max_inodes, tmpfs_fs **out);
/* Remount: change limits of a live fs; -TMPFS_EINVAL (and no change at all) if a nonzero limit is below the use. */
int tmpfs_set_limits(tmpfs_fs *fs, int set_size, uint64_t max_bytes, int set_inodes, uint64_t max_inodes);

#endif
