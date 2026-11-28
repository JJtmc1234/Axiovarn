/* SPDX-License-Identifier: GPL-3.0-only */
/* Glue between lock.c and the VFS descriptor layer. See lock_vfs.h. */
#include "lock_vfs.h"

static int key_of(const ax_file *f, uint64_t *dev, uint64_t *ino)
{
    if (!f || !f->dentry || !f->dentry->inode || !f->dentry->inode->sb) return 0;
    *dev = f->dentry->inode->sb->dev;
    *ino = f->dentry->inode->ino;
    return 1;
}

static void on_close(void *ctx, uint64_t owner, ax_file *f, int last)
{
    lockmgr *m = ctx;
    uint64_t dev, ino;
    if (!key_of(f, &dev, &ino)) return;
    lock_release_owner_file(m, dev, ino, owner, LOCK_CLASS_POSIX);
    if (last) lock_release_owner_file(m, dev, ino, (uint64_t)(uintptr_t)f, LOCK_CLASS_FLOCK);
}

static void on_exit(void *ctx, uint64_t owner)
{
    lock_release_owner(ctx, owner, LOCK_CLASS_POSIX);
}

int lock_vfs_install(lockmgr *m)
{
    ax_file_hooks h = { .close = on_close, .exit = on_exit, .ctx = m };
    return ax_vfs_set_file_hooks(&h);
}

void lock_vfs_uninstall(void)
{
    ax_vfs_set_file_hooks(NULL);
}

int lock_vfs_flock(lockmgr *m, ax_fdtable *t, int fd, int op)
{
    ax_file *f = ax_fd_get(t, fd);
    uint64_t dev, ino;
    if (!f) return -AX_EBADF;
    if (!key_of(f, &dev, &ino)) return -AX_EBADF;
    return lock_flock(m, dev, ino, (uint64_t)(uintptr_t)f, op);
}

int lock_vfs_posix_set(lockmgr *m, ax_fdtable *t, int fd, int type, uint64_t start, uint64_t len,
                       int wait)
{
    ax_file *f = ax_fd_get(t, fd);
    uint64_t dev, ino;
    if (!f || !key_of(f, &dev, &ino)) return -AX_EBADF;
    /* POSIX: a read lock needs a descriptor open for reading, a write lock one open for writing */
    uint32_t acc = f->flags & AX_VFS_O_ACCMODE;
    if (type == LK_RD && acc == AX_O_WRONLY) return -AX_EBADF;
    if (type == LK_WR && acc == AX_O_RDONLY) return -AX_EBADF;
    return lock_posix_set(m, dev, ino, ax_fdtable_owner(t), type, start, len, wait);
}

int lock_vfs_posix_get(lockmgr *m, ax_fdtable *t, int fd, int type, uint64_t start, uint64_t len,
                       lock_info *out)
{
    ax_file *f = ax_fd_get(t, fd);
    uint64_t dev, ino;
    if (!f || !key_of(f, &dev, &ino)) return -AX_EBADF;
    return lock_posix_get(m, dev, ino, ax_fdtable_owner(t), type, start, len, out);
}
