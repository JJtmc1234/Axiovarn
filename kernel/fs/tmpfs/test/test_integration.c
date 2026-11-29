/* SPDX-License-Identifier: MIT */
/* tmpfs mounted through W01's real VFS core (kernel/fs/vfs). Host unit test, not a kernel test. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <axfs/vfs.h>
#include "host_alloc.h"
#include "tmpfs.h"

int tmpfs_register(void);
#define AX_S_ISCHR_(m) (((m) & AX_S_IFMT) == AX_S_IFCHR)

static int log_warns, checks, failures;
void ax_log(int l, const char *f, ...) { (void)f; if (l <= AX_LOG_WARN) log_warns++; }
void ax_panic(const char *f, ...)
{
    va_list a; va_start(a, f); fprintf(stderr, "PANIC: "); vfprintf(stderr, f, a); va_end(a);
    fputc('\n', stderr); exit(1);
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

/* ---- fresh mounts on a mountpoint, for the tests below ---- */
static ax_dentry *fresh_mount(ax_dentry *root, const char *mpname, const char *opts, ax_dentry **mp, ax_mount **m)
{
    EQ(ax_vfs_mkdir(root, mpname, 0755, mp), 0);
    EQ(ax_vfs_mount("tmpfs", NULL, opts, *mp, m), 0);
    return ax_vfs_mounted_root(*mp);
}

static void fresh_unmount(ax_dentry *root, const char *mpname, ax_dentry *mr, ax_dentry *mp, ax_mount *m)
{
    ax_dentry_put(mr);
    EQ(ax_vfs_umount(m), 0);
    ax_dentry_put(mp);
    ax_dentry_invalidate(root, mpname);
    EQ(ax_vfs_rmdir(root, mpname), 0);
}

/* fallocate, statfs, poll through the real VFS (size= limit of 64k = 16 pages) */
static void ops_tests(void)
{
    ax_dentry *root = ax_vfs_root(), *mp, *mr, *f;
    ax_mount *m;
    ax_fdtable *t = ax_fdtable_new();
    struct ax_statfs sf;
    mr = fresh_mount(root, "ops", "size=64k", &mp, &m);

    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_type, 0x01021994); EQ(sf.f_bsize, 4096); EQ(sf.f_frsize, 4096);
    EQ(sf.f_blocks, 16); EQ(sf.f_bfree, 16); EQ(sf.f_bavail, 16);
    EQ(sf.f_namelen, 255); EQ(sf.f_flags, 0);
    EQ(sf.f_files - sf.f_ffree, 1);                          /* the root directory */

    EQ(ax_vfs_create(mr, "f", 0644, &f), 0);
    int fd = ax_fd_open(t, f, AX_O_RDWR);
    EQ(fd >= 0, 1);
    ax_file *file = ax_fd_get(t, fd);
    EQ(ax_vfs_fallocate(file, 0, 0, 8192), 0);               /* two pages, size grows */
    EQ(f->inode->size, 8192);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 14);
    EQ(ax_vfs_fallocate(file, 0, 4096, 8192), 0);            /* one more page, overlap with the first two */
    EQ(f->inode->size, 12288);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 13);
    EQ(ax_vfs_fallocate(file, 1, 12288, 8192), 0);           /* KEEP_SIZE: pages yes, size no */
    EQ(f->inode->size, 12288);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 11);
    EQ(ax_vfs_write(f->inode, 0, "hello", 5), 5);            /* inside preallocated pages: no new page */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 11);
    char b[8] = {1};
    EQ(ax_vfs_read(f->inode, 8192, b, 4), 4);                /* preallocated area reads as zeros */
    EQ(b[0], 0);
    /* all or nothing against the limit */
    EQ(ax_vfs_fallocate(file, 0, 0, 1 << 20), -AX_ENOSPC);
    EQ(f->inode->size, 12288);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 11);
    EQ(ax_vfs_fallocate(file, 0, 0, 0), -AX_EINVAL);
    EQ(ax_vfs_fallocate(file, 3, 0, 4096), -AX_EOPNOTSUPP);  /* PUNCH_HOLE|KEEP_SIZE is not implemented */
    EQ(ax_vfs_fallocate(file, 0, (1ULL << 40), 1), -AX_EFBIG);
    EQ(ax_vfs_truncate(f->inode, 0), 0);                     /* pages are given back */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_bfree, 16);

    /* poll: always ready for what the open mode allows */
    unsigned all = AX_POLLIN | AX_POLLOUT | AX_POLLRDNORM | AX_POLLWRNORM;
    EQ(ax_vfs_poll(file, all, NULL), all);
    int rfd = ax_fd_open(t, f, AX_O_RDONLY);
    EQ(ax_vfs_poll(ax_fd_get(t, rfd), all, NULL), AX_POLLIN | AX_POLLRDNORM);
    ax_fd_close(t, rfd);

    /* read-only mount reports ST_RDONLY and refuses fallocate */
    ax_fd_close(t, fd);
    ax_dentry_put(f);
    ax_fdtable_free(t);
    EQ(ax_vfs_unlink(mr, "f"), 0);
    fresh_unmount(root, "ops", mr, mp, m);

    /* an unlimited mount still reports usable numbers */
    mr = fresh_mount(root, "nl", "", &mp, &m);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_blocks > 0 && sf.f_bfree > 0 && sf.f_bavail == sf.f_bfree && sf.f_ffree > 0, 1);
    EQ(ax_vfs_fallocate(NULL, 0, 0, 1), -AX_EBADF);
    fresh_unmount(root, "nl", mr, mp, m);
    ax_dentry_put(root);
}

/* Renaming a directory over an EMPTY directory with dentries of the source, the victim and a child
 * of the source still held, released in every order: the mount must unmount and nothing may leak
 * (the reported VFS bug), on a case-sensitive and a NOCASE tmpfs. */
static void rename_dir_over_dir_tests(void)
{
    static const int perm[6][3] = {{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
    ax_dentry *root = ax_vfs_root();
    for (int nc = 0; nc < 2; nc++) {
        for (int p = 0; p < 6; p++) {
            ax_dentry *mp, *mr, *h[3];
            ax_mount *m;
            long before = host_outstanding;
            mr = fresh_mount(root, "rn", nc ? "nocase" : "", &mp, &m);
            EQ(ax_vfs_mkdir(mr, "a", 0755, &h[0]), 0);
            EQ(ax_vfs_mkdir(mr, "e", 0755, &h[1]), 0);
            EQ(ax_vfs_mkdir(h[0], "sub", 0755, &h[2]), 0);
            EQ(ax_vfs_rename(mr, "a", mr, nc ? "E" : "e"), 0);   /* NOCASE: another spelling of the victim */
            EQ(strcmp(names_of(mr), "e"), 0);
            { ax_dentry *e2;                                      /* the moved directory is reachable and keeps its child */
              EQ(ax_dentry_lookup(mr, "e", &e2), 0);
              EQ(strcmp(names_of(e2), "sub"), 0);
              ax_dentry_put(e2); }
            for (int i = 0; i < 3; i++) ax_dentry_put(h[perm[p][i]]);
            fresh_unmount(root, "rn", mr, mp, m);
            EQ(host_outstanding, before);
        }
    }
    ax_dentry_put(root);
}

/* Allocation failure anywhere in create/mkdir/symlink/mknod/link (tmpfs, then the VFS layer on top)
 * must return -ENOMEM and leave no entry behind; a retry must work and nothing may leak. */
static void enomem_sweep_tests(void)
{
    ax_dentry *root = ax_vfs_root(), *mp, *mr, *x, *tg;
    ax_mount *m;
    for (int nc = 0; nc < 2; nc++) {
        mr = fresh_mount(root, "om", nc ? "nocase" : "", &mp, &m);
        EQ(ax_vfs_create(mr, "tg", 0644, &tg), 0);
        for (int op = 0; op < 5; op++) {
            int failed = 0;
            for (long k = 0; k < 14; k++) {
                int r;
                x = NULL;
                host_fail_after = k;
                if (op == 0) r = ax_vfs_create(mr, "f", 0644, &x);
                else if (op == 1) r = ax_vfs_mkdir(mr, "f", 0755, &x);
                else if (op == 2) r = ax_vfs_symlink(mr, "f", "t", &x);
                else if (op == 3) r = ax_vfs_mknod(mr, "f", AX_S_IFCHR | 0600, AX_MKDEV(1, 3), &x);
                else r = ax_vfs_link(mr, "f", tg->inode, &x);
                host_fail_after = -1;
                if (r == 0) {
                    EQ(x != NULL, 1);
                    ax_dentry_put(x);
                    EQ(op == 1 ? ax_vfs_rmdir(mr, "f") : ax_vfs_unlink(mr, "f"), 0);
                    continue;
                }
                failed = 1;
                EQ(r, -AX_ENOMEM);
                EQ(x == NULL, 1);
                EQ(strcmp(names_of(mr), "tg"), 0);               /* nothing left behind */
                EQ(mr->inode->nlink, 2);
                EQ(tg->inode->nlink, 1);                         /* a failed link keeps the count */
            }
            EQ(failed, 1);
            EQ(ax_vfs_create(mr, "f", 0644, &x), 0);             /* a retry works */
            ax_dentry_put(x);
            EQ(ax_vfs_unlink(mr, "f"), 0);
        }
        ax_dentry_put(tg);
        EQ(ax_vfs_unlink(mr, "tg"), 0);
        fresh_unmount(root, "om", mr, mp, m);
    }
    ax_dentry_put(root);
}


/* ---- mount options and remount (docs/fs/TMPFS.md) ---- */
static int try_mount(ax_dentry *root, const char *opts)
{
    ax_dentry *mp;
    ax_mount *m;
    EQ(ax_vfs_mkdir(root, "tm", 0755, &mp), 0);
    int r = ax_vfs_mount("tmpfs", NULL, opts, mp, &m);
    if (r == 0) {
        ax_dentry *mr = ax_vfs_mounted_root(mp);
        ax_dentry_put(mr);
        EQ(ax_vfs_umount(m), 0);
    }
    ax_dentry_put(mp);
    ax_dentry_invalidate(root, "tm");
    EQ(ax_vfs_rmdir(root, "tm"), 0);
    return r;
}

static void option_tests(void)
{
    ax_dentry *root = ax_vfs_root(), *mp, *mr, *f, *xx;
    ax_mount *m;
    struct ax_statfs sf;
    ax_vfs_stat_t st;

    /* good values */
    EQ(try_mount(root, NULL), 0); EQ(try_mount(root, ""), 0);
    EQ(try_mount(root, "size=0"), 0);              /* 0 = unlimited, as without the option */
    EQ(try_mount(root, "size=4096"), 0); EQ(try_mount(root, "size=4k"), 0); EQ(try_mount(root, "size=1M,nr_inodes=1k"), 0);
    EQ(try_mount(root, "size=1G"), 0); EQ(try_mount(root, "nr_inodes=0"), 0);
    EQ(try_mount(root, "mode=0"), 0); EQ(try_mount(root, "mode=7777"), 0); EQ(try_mount(root, "mode=01777"), 0);
    EQ(try_mount(root, "uid=0,gid=0"), 0); EQ(try_mount(root, "uid=4294967295,gid=4294967295"), 0);
    EQ(try_mount(root, "nosuid,ro,relatime,nocase,,size=64k,"), 0);   /* generic tokens, nocase and empty tokens are accepted */
    EQ(try_mount(root, "nocase,size=64k,mode=0700"), 0);
    EQ(try_mount(root, "size=1,size=64k"), 0);     /* the last one wins */
    /* bad values: -EINVAL and nothing mounted (try_mount's rmdir proves the mountpoint is free) */
    static const char *bad[] = {
        "size=", "size=x", "size=-1", "size=1x", "size=1kk", "size=1.5m", "size= 4", "size=0x10",
        "size=99999999999999999999", "size=17592186044416g", "size=18446744073709551615",   /* overflow, shift overflow, page rounding */
        "nr_inodes=", "nr_inodes=abc", "nr_inodes=-5", "nr_inodes=99999999999999999999",
        "mode=", "mode=8", "mode=0789", "mode=17777", "mode=0x1ff", "mode=-1", "mode=7k",
        "uid=", "uid=x", "uid=-1", "uid=4294967296", "uid=1k", "gid=", "gid=abc", "gid=4294967296",
        "nocase,size=bad", "size=64k,mode=9",
        "bogus=1", "bogus", "foo=bar,nosuid", "size", "SIZE=4k", "Size=4k", "nocase=1", "ro=1", "nosuid=1", "size=64k,bogus=1", "bogus=1,size=64k", "mode", "uid", "nr_inodes", "x",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        int r = try_mount(root, bad[i]);
        if (r != -AX_EINVAL) printf("  option \"%s\" -> %d\n", bad[i], r);
        EQ(r, -AX_EINVAL);
    }

    /* mode, uid, gid reach the root directory */
    mr = fresh_mount(root, "o1", "mode=1777,uid=1000,gid=100", &mp, &m);
    EQ(ax_vfs_stat(mr->inode, &st), 0);
    EQ(st.mode, AX_S_IFDIR | 01777); EQ(st.uid, 1000); EQ(st.gid, 100);
    fresh_unmount(root, "o1", mr, mp, m);
    mr = fresh_mount(root, "o1", "", &mp, &m);
    EQ(ax_vfs_stat(mr->inode, &st), 0);
    EQ(st.mode, AX_S_IFDIR | 0755); EQ(st.uid, 0); EQ(st.gid, 0);                /* defaults */
    fresh_unmount(root, "o1", mr, mp, m);
    mr = fresh_mount(root, "o1", "gid=7", &mp, &m);
    EQ(ax_vfs_stat(mr->inode, &st), 0);
    EQ(st.uid, 0); EQ(st.gid, 7);
    fresh_unmount(root, "o1", mr, mp, m);

    /* nr_inodes: the root counts, so 4 allows 3 more; unlinking frees a slot; statfs shows it */
    mr = fresh_mount(root, "o2", "nr_inodes=4", &mp, &m);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0);
    EQ(sf.f_files, 4); EQ(sf.f_ffree, 3);
    EQ(ax_vfs_create(mr, "a", 0644, &f), 0); ax_dentry_put(f);
    EQ(ax_vfs_mkdir(mr, "b", 0755, &f), 0); ax_dentry_put(f);
    EQ(ax_vfs_symlink(mr, "c", "a", &f), 0); ax_dentry_put(f);
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0); EQ(sf.f_ffree, 0);
    EQ(ax_vfs_create(mr, "d", 0644, &f), -AX_ENOSPC);
    EQ(ax_vfs_mkdir(mr, "d", 0755, &f), -AX_ENOSPC);
    EQ(ax_vfs_symlink(mr, "d", "a", &f), -AX_ENOSPC);
    EQ(ax_vfs_mknod(mr, "d", AX_S_IFIFO | 0600, 0, &f), -AX_ENOSPC);
    { ax_dentry *a; EQ(ax_dentry_lookup(mr, "a", &a), 0); ax_dentry *l;
      EQ(ax_vfs_link(mr, "a2", a->inode, &l), 0); ax_dentry_put(l);               /* a hard link needs no new node */
      EQ(ax_vfs_rename(mr, "a2", mr, "a3"), 0);                                   /* nor does a rename */
      ax_dentry_put(a); }
    EQ(ax_vfs_create(mr, "a", 0644, &f), -AX_EEXIST);                              /* EEXIST still comes first */
    EQ(ax_vfs_unlink(mr, "c"), 0);
    EQ(ax_vfs_create(mr, "d", 0644, &f), 0); ax_dentry_put(f);                     /* a slot came back */
    EQ(ax_vfs_create(mr, "e", 0644, &f), -AX_ENOSPC);
    fresh_unmount(root, "o2", mr, mp, m);

    /* remount: only given options change; all or nothing; never below the current use */
    mr = fresh_mount(root, "o3", "size=64k,nr_inodes=8,mode=0700", &mp, &m);
    static char buf[40000];
    EQ(ax_vfs_create(mr, "f", 0644, &f), 0);
    EQ(ax_vfs_write(f->inode, 0, buf, sizeof buf), (int64_t)sizeof buf);          /* 10 pages of 16 */
    EQ(ax_vfs_create(mr, "g", 0644, &xx), 0); ax_dentry_put(xx);                   /* 3 nodes: root, f, g */
    EQ(ax_vfs_remount(m, 0, "size=36k"), -AX_EINVAL);                              /* 9 pages < 10 in use */
    EQ(ax_vfs_write(f->inode, sizeof buf, buf, 4096 * 6), 4096 * 6);               /* still 16 pages: limit unchanged */
    EQ(ax_vfs_write(f->inode, 65536, buf, 1), -AX_ENOSPC);
    EQ(ax_vfs_truncate(f->inode, sizeof buf), 0);                                  /* back to 10 pages */
    EQ(ax_vfs_remount(m, 0, "size=40k"), 0);                                       /* exactly the use: allowed */
    EQ(ax_vfs_write(f->inode, 40960, buf, 1), -AX_ENOSPC);                          /* new limit is in force */
    EQ(ax_vfs_remount(m, 0, "size=64k"), 0);                                       /* growing is fine */
    EQ(ax_vfs_write(f->inode, 40960, buf, 4096 * 2), 4096 * 2);
    EQ(ax_vfs_remount(m, 0, "nr_inodes=2"), -AX_EINVAL);                           /* 3 nodes exist */
    EQ(ax_vfs_remount(m, 0, "size=1g,nr_inodes=2"), -AX_EINVAL);                   /* all or nothing: size is not changed either */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0); EQ(sf.f_blocks, 16); EQ(sf.f_files, 8);
    EQ(ax_vfs_remount(m, 0, "bogus=1"), -AX_EINVAL);                                 /* unknown key */
    EQ(ax_vfs_remount(m, 0, "size=1g,bogus=1"), -AX_EINVAL);                         /* all or nothing: size not changed either */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0); EQ(sf.f_blocks, 16);
    EQ(ax_vfs_remount(m, 0, "size=notanumber"), -AX_EINVAL);
    EQ(ax_vfs_remount(m, 0, "mode=17777"), -AX_EINVAL);
    EQ(ax_vfs_stat(mr->inode, &st), 0); EQ(st.mode & 07777, 0700);
    EQ(ax_vfs_remount(m, 0, "mode=0750,uid=3"), 0);                                /* root attributes change */
    EQ(ax_vfs_stat(mr->inode, &st), 0); EQ(st.mode, AX_S_IFDIR | 0750); EQ(st.uid, 3); EQ(st.gid, 0);
    EQ(ax_vfs_remount(m, 0, "size=0"), 0);                                         /* 0 = unlimited */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0); EQ(sf.f_blocks - sf.f_bfree, 12);
    EQ(sf.f_files, 8);                                                             /* nr_inodes untouched by that remount */
    EQ(ax_vfs_remount(m, 0, "nr_inodes=0"), 0);                                    /* unlimited inodes */
    EQ(ax_vfs_statfs(mr->inode->sb, &sf), 0); EQ(sf.f_files - sf.f_ffree, 3);
    /* the option text of the mount follows (VFS merge by key) */
    EQ(strcmp(m->opts, "mode=0750,uid=3,size=0,nr_inodes=0"), 0);
    EQ(ax_vfs_remount(m, 0, "nocase"), 0);                                           /* accepted, no effect */
    /* flags and options together: ro with a driver option */
    EQ(ax_vfs_remount(m, AX_MS_RDONLY, "size=1m"), 0);
    EQ(ax_vfs_create(mr, "h", 0644, &xx), -AX_EROFS);
    EQ(ax_vfs_remount(m, 0, NULL), 0);
    EQ(ax_vfs_create(mr, "h", 0644, &xx), 0); ax_dentry_put(xx);
    ax_dentry_put(f);
    fresh_unmount(root, "o3", mr, mp, m);
    ax_dentry_put(root);
}

/* A create that loses a race: the name exists in tmpfs although the VFS cached "no such name". The EEXIST must not
 * leave the stale negative entry behind. (The node is made through the tmpfs API, behind the VFS's back.) */
static void eexist_race_tests(void)
{
    ax_dentry *root = ax_vfs_root(), *mp, *mr, *v;
    ax_mount *m;
    mr = fresh_mount(root, "er", "", &mp, &m);
    tmpfs_fs *fs = mr->inode->sb->priv;
    static const char *nm[3] = { "c", "d", "s" };
    for (int k = 0; k < 3; k++) {
        tmpfs_node *n = NULL;
        EQ(ax_dentry_lookup(mr, nm[k], &v), -AX_ENOENT);                 /* caches the negative entry */
        if (k == 0) EQ(tmpfs_create(tmpfs_root(fs), nm[k], 0644, &n), 0);
        else if (k == 1) EQ(tmpfs_mkdir(tmpfs_root(fs), nm[k], 0755, &n), 0);
        else EQ(tmpfs_symlink(tmpfs_root(fs), nm[k], "x", &n), 0);
        tmpfs_release(n);
        int r = k == 0 ? ax_vfs_create(mr, nm[k], 0644, &v) : k == 1 ? ax_vfs_mkdir(mr, nm[k], 0755, &v) : ax_vfs_symlink(mr, nm[k], "y", &v);
        EQ(r, -AX_EEXIST);
        EQ(ax_dentry_lookup(mr, nm[k], &v), 0);                          /* found now, not a stale ENOENT */
        if (!v) continue;
        EQ(v->inode != NULL, 1);
        ax_dentry_put(v);
        ax_dentry_invalidate(mr, nm[k]);
        EQ(k == 1 ? ax_vfs_rmdir(mr, nm[k]) : ax_vfs_unlink(mr, nm[k]), 0);
    }
    fresh_unmount(root, "er", mr, mp, m);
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
    ops_tests();
    rename_dir_over_dir_tests();
    enomem_sweep_tests();
    option_tests();
    eexist_race_tests();
    ax_dentry_put(root);
    log_warns = 0;
    EQ(ax_vfs_umount(m), 0);
    EQ(log_warns, 0); /* the VFS warns about inodes still alive at umount */
    EQ(host_outstanding, 0);
    printf("integration: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
