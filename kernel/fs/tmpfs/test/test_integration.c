/* SPDX-License-Identifier: MIT */
/* tmpfs mounted through W01's real VFS core (kernel/fs/vfs). Host unit test, not a kernel test. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <axfs/vfs.h>
#include "host_alloc.h"

int tmpfs_register(void);
#define AX_S_ISCHR_(m) (((m) & AX_S_IFMT) == AX_S_IFCHR)

static int log_warns, checks, failures;
void ax_log(int l, const char *f, ...) { (void)f; if (l <= AX_LOG_WARN) log_warns++; }
void ax_panic(const char *f, ...)
{
    va_list a; va_start(a, f); fprintf(stderr, "PANIC: "); vfprintf(stderr, f, a); va_end(a);
    fputc('\n', stderr); abort();
}
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("  FAIL line %d: %s == %lld, want %lld\n", __LINE__, #a, _a, _b); } } while (0)

int main(void)
{
    EQ(tmpfs_register(), 0);
    ax_mount *m;
    EQ(ax_vfs_mount("tmpfs", NULL, "size=64k", NULL, &m), 0);
    ax_dentry *root = ax_vfs_root(), *d, *f, *s, *x;
    EQ(root != NULL, 1);

    EQ(ax_vfs_mkdir(root, "etc", 0755, &d), 0);
    EQ(ax_vfs_create(d, "motd", 0644, &f), 0);
    ax_fdtable *t = ax_fdtable_new();
    int fd = ax_fd_open(t, f, AX_O_RDWR);
    EQ(fd, 0);
    EQ(ax_fd_write(t, fd, "welcome", 7), 7);
    EQ(ax_fd_seek(t, fd, 0, AX_SEEK_SET), 0);
    char b[16] = {0};
    EQ(ax_fd_read(t, fd, b, sizeof b), 7);
    EQ(strcmp(b, "welcome"), 0);
    ax_vfs_stat_t st;
    EQ(ax_fd_fstat(t, fd, &st), 0);
    EQ(st.size, 7);
    EQ(st.dev != 0, 1);

    /* rename across directories keeps the open file valid */
    EQ(ax_vfs_rename(d, "motd", root, "motd2"), 0);
    EQ(ax_dentry_lookup(d, "motd", &x), -AX_ENOENT);
    EQ(ax_dentry_lookup(root, "motd2", &x), 0);
    EQ(x->inode == f->inode, 1);
    ax_dentry_put(x);

    /* unlink while open: reads still work, then the last close frees the node */
    EQ(ax_vfs_unlink(root, "motd2"), 0);
    EQ(ax_fd_seek(t, fd, 0, AX_SEEK_SET), 0);
    memset(b, 0, sizeof b);
    EQ(ax_fd_read(t, fd, b, sizeof b), 7);
    EQ(f->inode->nlink, 0);
    EQ(ax_fd_close(t, fd), 0);
    ax_dentry_put(f);

    EQ(ax_vfs_symlink(d, "ln", "/etc/motd", &s), 0);
    char lb[32];
    EQ(ax_vfs_readlink(s->inode, lb, sizeof lb), 9);
    ax_dentry_put(s);

    /* directory listing through the fd layer */
    int dfd = ax_fd_open(t, d, AX_O_RDONLY | AX_O_DIRECTORY);
    EQ(dfd >= 0, 1);
    ax_dirent de;
    int n = 0, saw_ln = 0;
    while (ax_fd_getdents(t, dfd, &de) == 1) {
        n++;
        if (!strcmp(de.name, "ln")) saw_ln = 1;
    }
    EQ(saw_ln, 1);
    EQ(n >= 1, 1);
    ax_fd_close(t, dfd);

    EQ(ax_vfs_rmdir(root, "etc"), -AX_ENOTEMPTY);
    EQ(ax_vfs_unlink(d, "ln"), 0);
    EQ(ax_vfs_rmdir(root, "etc"), 0);
    ax_dentry_put(d);

    /* hard link and setattr through the VFS */
    ax_dentry *l;
    EQ(ax_vfs_create(root, "orig", 0644, &f), 0);
    EQ(ax_vfs_write(f->inode, 0, "abc", 3), 3);
    EQ(ax_vfs_link(root, "alias", f->inode, &l), 0);
    EQ(l->inode == f->inode, 1);
    EQ(f->inode->nlink, 2);
    EQ(ax_vfs_unlink(root, "orig"), 0);
    EQ(f->inode->nlink, 1);
    ax_setattr sa;
    memset(&sa, 0, sizeof sa);
    sa.valid = AX_ATTR_MODE | AX_ATTR_UID | AX_ATTR_GID | AX_ATTR_MTIME;
    sa.mode = 0600; sa.uid = 1000; sa.gid = 100; sa.mtime = 12345;
    EQ(ax_vfs_setattr(l->inode, &sa), 0);
    EQ(ax_vfs_stat(l->inode, &st), 0);
    EQ(st.mode, AX_S_IFREG | 0600);
    EQ(st.uid, 1000); EQ(st.gid, 100); EQ(st.mtime, 12345);
    memset(&sa, 0, sizeof sa);
    sa.valid = AX_ATTR_GID;
    sa.gid = 7;
    EQ(ax_vfs_setattr(l->inode, &sa), 0);
    EQ(ax_vfs_stat(l->inode, &st), 0);
    EQ(st.uid, 1000); EQ(st.gid, 7); /* uid untouched */
    memset(&sa, 0, sizeof sa);
    sa.valid = AX_ATTR_SIZE;
    sa.size = 1;
    EQ(ax_vfs_setattr(l->inode, &sa), 0);
    EQ(l->inode->size, 1);
    ax_dentry_put(l);
    ax_dentry_put(f);
    EQ(ax_vfs_unlink(root, "alias"), 0);

    /* mknod through the VFS, as initramfs needs for /dev/console */
    ax_dentry *nd;
    EQ(ax_vfs_mknod(root, "console", AX_S_IFCHR | 0600, AX_MKDEV(5, 1), &nd), 0);
    EQ(ax_vfs_stat(nd->inode, &st), 0);
    EQ(AX_S_ISCHR_(st.mode), 1);
    EQ(st.rdev, AX_MKDEV(5, 1));
    EQ(nd->inode->rdev, AX_MKDEV(5, 1));
    ax_dentry_put(nd);
    EQ(ax_dentry_lookup(root, "console", &nd), 0);
    EQ(nd->inode->rdev, AX_MKDEV(5, 1));
    ax_dirent dd;
    uint64_t dc = 0;
    int is_chr = 0;
    while (ax_vfs_readdir(root->inode, &dc, &dd) == 1)
        if (!strcmp(dd.name, "console")) is_chr = dd.type == AX_DT_CHR;
    EQ(is_chr, 1);
    ax_dentry_put(nd);
    EQ(ax_vfs_mknod(root, "fifo0", AX_S_IFIFO | 0600, 0, &nd), 0);
    EQ(nd->inode->rdev, 0);
    ax_dentry_put(nd);
    EQ(ax_vfs_mknod(root, "bad", AX_S_IFDIR | 0755, 0, &nd), -AX_EPERM); /* the VFS rejects dirs */
    EQ(ax_vfs_unlink(root, "console"), 0);
    EQ(ax_vfs_unlink(root, "fifo0"), 0);

    /* size limit via mount option */
    EQ(ax_vfs_create(root, "big", 0644, &f), 0);
    static char buf[70000];
    EQ(ax_vfs_write(f->inode, 0, buf, sizeof buf), 65536);
    EQ(ax_vfs_write(f->inode, 65536, buf, 1), -AX_ENOSPC);
    ax_dentry_put(f);
    EQ(ax_vfs_unlink(root, "big"), 0);

    ax_fdtable_free(t);
    ax_dentry_put(root);
    log_warns = 0;
    EQ(ax_vfs_umount(m), 0);
    EQ(log_warns, 0); /* the VFS warns about inodes still alive at umount */
    EQ(host_outstanding, 0);
    printf("integration: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
