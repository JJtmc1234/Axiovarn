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

/* directory entry names, in listing order, joined with ',' */
static const char *names_of(ax_dentry *dir)
{
    static char out[512];
    ax_dirent e;
    uint64_t c = 0;
    out[0] = 0;
    while (ax_vfs_readdir(dir->inode, &c, &e) == 1) {
        if (!strcmp(e.name, ".") || !strcmp(e.name, "..")) continue;
        if (out[0]) strcat(out, ",");
        strcat(out, e.name);
    }
    return out;
}

static void put_text(ax_dentry *dir, const char *name, const char *text)
{
    ax_dentry *f;
    EQ(ax_vfs_create(dir, name, 0644, &f), 0);
    EQ(ax_vfs_write(f->inode, 0, text, strlen(text)), (int64_t)strlen(text));
    ax_dentry_put(f);
}

static const char *text_of(ax_dentry *dir, const char *name)
{
    static char buf[64];
    ax_dentry *f;
    buf[0] = 0;
    if (ax_dentry_lookup(dir, name, &f) != 0) return "<missing>";
    int64_t n = ax_vfs_read(f->inode, 0, buf, sizeof buf - 1);
    ax_dentry_put(f);
    buf[n < 0 ? 0 : n] = 0;
    return buf;
}

/* NOCASE tmpfs: the ops resolve a differently spelled name to the stored one (exact wins, then one
 * folded match) and keep the stored spelling. */
static void nocase_tests(void)
{
    ax_mount *m;
    ax_dentry *root = ax_vfs_root(), *mp, *cr, *x;
    EQ(ax_vfs_mkdir(root, "ci", 0755, &mp), 0);
    EQ(ax_vfs_mount("tmpfs", NULL, "nocase", mp, &m), 0);
    cr = ax_vfs_mounted_root(mp);

    put_text(cr, "ReadMe.txt", "r");
    EQ(ax_vfs_unlink(cr, "readme.TXT"), 0);
    EQ(strcmp(names_of(cr), ""), 0);
    EQ(ax_vfs_unlink(cr, "readme.TXT"), -AX_ENOENT);

    EQ(ax_vfs_mkdir(cr, "Sub", 0755, &x), 0);
    ax_dentry_put(x);
    EQ(ax_vfs_rmdir(cr, "sUB"), 0);
    EQ(strcmp(names_of(cr), ""), 0);
    EQ(ax_vfs_rmdir(cr, "sub"), -AX_ENOENT);

    /* rename through another source spelling */
    put_text(cr, "Alpha", "data");
    EQ(ax_vfs_rename(cr, "aLPHA", cr, "Beta"), 0);
    EQ(strcmp(names_of(cr), "Beta"), 0);
    EQ(strcmp(text_of(cr, "beta"), "data"), 0);

    /* rename onto a differently spelled existing entry replaces it and keeps its stored spelling */
    put_text(cr, "Delta", "old");
    EQ(ax_vfs_rename(cr, "BETA", cr, "dELTA"), 0);
    EQ(strcmp(names_of(cr), "Delta"), 0);
    EQ(strcmp(text_of(cr, "DELTA"), "data"), 0);

    /* case-only rename stores the new spelling (pinned behaviour) */
    EQ(ax_vfs_rename(cr, "delta", cr, "DELTA"), 0);
    EQ(strcmp(names_of(cr), "DELTA"), 0);

    /* with the dentry cache empty the filesystem itself must fold: lookup, create guard */
    put_text(cr, "MiXed", "m");
    ax_dentry_invalidate(cr, "MiXed");
    ax_dentry_invalidate(cr, "mixed");
    EQ(strcmp(text_of(cr, "mIXED"), "m"), 0);
    ax_dentry_invalidate(cr, "MiXed");
    ax_dentry_invalidate(cr, "MIXED");
    EQ(ax_vfs_create(cr, "MIXED", 0644, &x), -AX_EEXIST);
    EQ(ax_vfs_mkdir(cr, "mixed", 0755, &x), -AX_EEXIST);
    EQ(ax_vfs_symlink(cr, "MiXeD", "t", &x), -AX_EEXIST);
    EQ(strcmp(names_of(cr), "DELTA,MiXed"), 0);
    ax_dentry_invalidate(cr, "MiXed");
    EQ(ax_vfs_unlink(cr, "MIXED"), 0);                      /* unlink with a cold cache */
    EQ(ax_vfs_unlink(cr, "DELTA"), 0);
    EQ(strcmp(names_of(cr), ""), 0);

    ax_dentry_put(cr);
    EQ(ax_vfs_umount(m), 0);
    ax_dentry_put(mp);
    EQ(ax_vfs_rmdir(root, "ci"), 0);
    ax_dentry_put(root);
}

/* A failed create must leave nothing behind when the inode wrapper cannot be allocated. This calls
 * the filesystem ops directly: the VFS's own dentry allocation after the op is W01's layer. */
static void create_rollback_tests(void)
{
    ax_dentry *root = ax_vfs_root(), *d;
    EQ(ax_vfs_mkdir(root, "rb", 0755, &d), 0);
    const ax_fs_ops *o = d->inode->sb->ops;
    for (int op = 0; op < 4; op++) {
        int failed_once = 0;
        for (long k = 0; k < 8; k++) {
            ax_inode *ni = NULL;
            host_fail_after = k;
            int r;
            if (op == 0) r = o->create(d->inode, "f", 0644, &ni);
            else if (op == 1) r = o->mkdir(d->inode, "f", 0755, &ni);
            else if (op == 2) r = o->symlink(d->inode, "f", "t", &ni);
            else r = o->mknod(d->inode, "f", AX_S_IFCHR | 0600, AX_MKDEV(1, 3), &ni);
            host_fail_after = -1;
            if (r == 0) {
                ax_inode_put(ni);
                EQ(op == 1 ? o->rmdir(d->inode, "f") : o->unlink(d->inode, "f"), 0);
                continue;
            }
            failed_once = 1;
            EQ(r, -AX_ENOMEM);
            EQ(strcmp(names_of(d), ""), 0);           /* nothing left behind */
            EQ(d->inode->nlink, 2);                    /* mkdir rollback restores the link count */
        }
        EQ(failed_once, 1);
    }
    ax_dentry_put(d);
    EQ(ax_vfs_rmdir(root, "rb"), 0);
    ax_dentry_put(root);
}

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
    nocase_tests();
    create_rollback_tests();
    ax_dentry_put(root);
    log_warns = 0;
    EQ(ax_vfs_umount(m), 0);
    EQ(log_warns, 0); /* the VFS warns about inodes still alive at umount */
    EQ(host_outstanding, 0);
    printf("integration: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
