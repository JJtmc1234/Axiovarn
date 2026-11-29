/* SPDX-License-Identifier: MIT */
/* perm glue through the real VFS core and W04's tmpfs. Host unit test, not a kernel test. */
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include "perm_vfs.h"
#include "host_alloc.h"

int tmpfs_register(void);
void ax_log(int l, const char *f, ...) { (void)l; (void)f; }
void ax_panic(const char *f, ...)
{ va_list a; va_start(a, f); fprintf(stderr, "PANIC: "); vfprintf(stderr, f, a); va_end(a); fflush(stderr); _exit(70); }

static int checks, failures;
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("FAIL line %d: %s == %lld, want %lld\n", __LINE__, #a, _a, _b); } } while (0)

static ax_vfs_stat_t st_of(ax_dentry *d) { ax_vfs_stat_t s; memset(&s, 0, sizeof s); ax_vfs_stat(d->inode, &s); return s; }

int main(void)
{
    ax_cred root, alice, bob;
    ax_cred_init_root(&root);
    ax_cred_init_user(&alice, 1000, 100);
    ax_cred_init_user(&bob, 1001, 101);

    EQ(tmpfs_register(), 0);
    ax_mount *m;
    EQ(ax_vfs_mount("tmpfs", NULL, "size=1m", NULL, &m), 0);
    ax_dentry *rootd = ax_vfs_root(), *d, *f, *x;

    /* world: /home/alice (0700 alice), /tmp (1777), /bin/tool (0755 root) */
    EQ(ax_perm_mkdir(&root, rootd, "home", 0755, 022, &d), 0);
    ax_dentry *home = d;
    EQ(ax_perm_mkdir(&root, home, "alice", 0700, 022, &d), 0);
    ax_setattr sa = { AX_ATTR_UID | AX_ATTR_GID, 0, 1000, 100, 0, 0, 0 };
    EQ(ax_vfs_setattr(d->inode, &sa), 0);
    ax_dentry *adir = d;
    EQ(ax_perm_mkdir(&root, rootd, "tmp", 01777, 0, &d), 0);
    ax_dentry *tmp = d;
    EQ(st_of(tmp).mode & 07777, 01777);

    /* directory search and creation */
    EQ(ax_perm_inode_lookup(&alice, adir->inode), 0);
    EQ(ax_perm_inode_lookup(&bob, adir->inode), -AX_EACCES);
    EQ(ax_perm_inode_lookup(&root, adir->inode), 0);          /* root override */
    EQ(ax_perm_create(&bob, adir, "evil", 0644, 022, &x), -AX_EACCES);
    EQ(ax_perm_create(&alice, adir, "notes", 0666, 022, &f), 0);
    ax_vfs_stat_t s = st_of(f);
    EQ(s.uid, 1000); EQ(s.gid, 100); EQ(s.mode, AX_S_IFREG | 0644);   /* umask applied */

    /* hostile modes and umasks from the syscall layer: type bits never leak, umask above 0777 only masks 0777 */
    { ax_dentry *g = NULL; ax_vfs_stat_t gs;
      EQ(ax_perm_create(&alice, adir, "m_all", 0xFFFFFFFFu, 0xFFFFFFFFu, &g), 0); gs = st_of(g);
      EQ(gs.mode & AX_S_IFMT, AX_S_IFREG); EQ(gs.mode & 07777, 07000); ax_dentry_put(g); g = NULL;      /* 0777 fully masked, suid/sgid/sticky kept */
      EQ(ax_perm_create(&alice, adir, "m_zero", 0xFFFFFFFFu, 0, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFREG | 07777); ax_dentry_put(g); g = NULL;
      EQ(ax_perm_create(&alice, adir, "m_type", AX_S_IFDIR | AX_S_IFLNK | 0644, 022, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFREG | 0644); ax_dentry_put(g); g = NULL;                                       /* caller's type bits ignored */
      EQ(ax_perm_create(&alice, adir, "m_hiumask", 0777, 0xFFFFFE00u, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFREG | 0777); ax_dentry_put(g); g = NULL;                                       /* bits above 0777 of umask do nothing */
      EQ(ax_perm_create(&alice, adir, "m_suid", 04755, 022, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFREG | 04755); ax_dentry_put(g); g = NULL;
      EQ(ax_perm_mkdir(&alice, adir, "d_all", 0xFFFFFFFFu, 0xFFFFFFFFu, &g), 0); gs = st_of(g);
      EQ(gs.mode & AX_S_IFMT, AX_S_IFDIR); EQ(gs.mode & 07777, 01000); ax_dentry_put(g); g = NULL;     /* sticky kept, suid/sgid dropped */
      EQ(ax_perm_mkdir(&alice, adir, "d_sg", 02755, 022, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFDIR | 0755); ax_dentry_put(g); g = NULL;                                      /* setgid not taken from the request */
      EQ(ax_perm_mkdir(&alice, adir, "d_type", AX_S_IFREG | 0700, 0, &g), 0); gs = st_of(g);
      EQ(gs.mode, AX_S_IFDIR | 0700); ax_dentry_put(g); g = NULL; }

    /* read / write */
    char b[16] = {0};
    EQ(ax_perm_write(&alice, f->inode, 0, "hello", 5), 5);
    EQ(ax_perm_write(&bob, f->inode, 0, "x", 1), -AX_EACCES);
    EQ(ax_perm_read(&bob, f->inode, 0, b, 5), 5);             /* 0644: other may read */
    EQ(memcmp(b, "hello", 5), 0);
    ax_dentry_put(f); f = NULL;
    /* real denial case: private file */
    EQ(ax_perm_create(&alice, adir, "secret", 0600, 077, &f), 0);
    EQ(ax_perm_write(&alice, f->inode, 0, "pw", 2), 2);
    EQ(ax_perm_read(&bob, f->inode, 0, b, 2), -AX_EACCES);
    EQ(ax_perm_read(&root, f->inode, 0, b, 2), 2);            /* root override */
    EQ(memcmp(b, "pw", 2), 0);
    EQ(ax_perm_read(&alice, f->inode, 0, b, 2), 2);
    /* supplementary group grants access when chmod'd 0060 and owned by group 77 */
    ax_setattr g = { AX_ATTR_GID | AX_ATTR_MODE, 0060, 0, 77, 0, 0, 0 };
    EQ(ax_vfs_setattr(f->inode, &g), 0);
    ax_cred carol; ax_cred_init_user(&carol, 1002, 55);
    EQ(ax_perm_read(&carol, f->inode, 0, b, 2), -AX_EACCES);
    EQ(ax_cred_add_group(&carol, 77), 0);
    EQ(ax_perm_read(&carol, f->inode, 0, b, 2), 2);
    ax_dentry_put(f);

    /* exec bit */
    EQ(ax_perm_create(&root, rootd, "tool", 0755, 0, &f), 0);
    EQ(ax_perm_may_exec(&bob, f->inode), 0);
    ax_setattr nx = { AX_ATTR_MODE, 0644, 0, 0, 0, 0, 0 };
    EQ(ax_vfs_setattr(f->inode, &nx), 0);
    EQ(ax_perm_may_exec(&bob, f->inode), -AX_EACCES);
    EQ(ax_perm_may_exec(&root, f->inode), -AX_EACCES);        /* no x bit anywhere */
    ax_setattr nx2 = { AX_ATTR_MODE, 0100, 0, 0, 0, 0, 0 };
    EQ(ax_vfs_setattr(f->inode, &nx2), 0);
    EQ(ax_perm_may_exec(&root, f->inode), 0);
    ax_dentry_put(f);

    /* sticky /tmp */
    EQ(ax_perm_create(&alice, tmp, "a", 0666, 0, &f), 0);
    ax_dentry_put(f);
    EQ(ax_perm_unlink(&bob, tmp, "a"), -AX_EPERM);     /* sticky violation is EPERM */
    EQ(ax_dentry_lookup(tmp, "a", &x), 0); ax_dentry_put(x);   /* still there */
    EQ(ax_perm_create(&bob, tmp, "b", 0666, 0, &f), 0);
    ax_dentry_put(f);
    EQ(ax_perm_unlink(&alice, tmp, "a"), 0);                   /* owner may */
    EQ(ax_perm_unlink(&root, tmp, "b"), 0);                    /* root may */
    EQ(ax_dentry_lookup(tmp, "a", &x), -AX_ENOENT);
    EQ(ax_perm_unlink(&alice, tmp, "nope"), -AX_ENOENT);

    /* setuid/setgid cleared on write by non-root, kept for root */
    EQ(ax_perm_create(&alice, tmp, "suid", 0777, 0, &f), 0);
    ax_setattr su = { AX_ATTR_MODE, 06755, 0, 0, 0, 0, 0 };
    EQ(ax_perm_setattr(&alice, f->inode, &su), 0);
    EQ(st_of(f).mode & 07777, 06755);   /* alice is in gid 100 == file gid, so sgid stays */
    EQ(ax_perm_write(&alice, f->inode, 0, "x", 1), 1);
    EQ(st_of(f).mode & 07777, 0755);
    EQ(ax_perm_setattr(&alice, f->inode, &su), 0);
    EQ(ax_perm_write(&root, f->inode, 0, "y", 1), 1);
    EQ(st_of(f).mode & 07777, 06755);
    /* chmod by a non-owner is refused; chown by a non-owner too; root may do both */
    EQ(ax_perm_setattr(&bob, f->inode, &su), -AX_EPERM);
    ax_setattr co = { AX_ATTR_UID, 0, 1001, 0, 0, 0, 0 };
    EQ(ax_perm_setattr(&alice, f->inode, &co), -AX_EPERM);     /* can't give file away */
    EQ(ax_perm_setattr(&root, f->inode, &co), 0);
    EQ(st_of(f).uid, 1001);
    /* chown by unprivileged owner to own group clears suid/sgid */
    ax_setattr cg = { AX_ATTR_GID, 0, 0, 101, 0, 0, 0 };
    EQ(ax_perm_setattr(&bob, f->inode, &cg), 0);
    EQ(st_of(f).mode & 07777, 0755);
    ax_dentry_put(f);

    /* setgid directory inheritance */
    ax_setattr sg = { AX_ATTR_MODE | AX_ATTR_GID, 02777, 0, 500, 0, 0, 0 };
    EQ(ax_vfs_setattr(tmp->inode, &sg), 0);
    EQ(ax_perm_mkdir(&alice, tmp, "proj", 0755, 022, &f), 0);
    s = st_of(f);
    EQ(s.gid, 500); EQ(s.mode & AX_S_ISGID, AX_S_ISGID); EQ(s.uid, 1000);
    ax_dentry_put(f);

    ax_dentry_put(tmp); ax_dentry_put(adir); ax_dentry_put(home); ax_dentry_put(rootd);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
