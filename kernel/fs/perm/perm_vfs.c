/* SPDX-License-Identifier: GPL-3.0-only */
#include "perm_vfs.h"

void ax_perm_attr_of(const ax_inode *ino, ax_perm_attr *out)
{
    out->mode = ino->mode; out->uid = ino->uid; out->gid = ino->gid;
}

int ax_perm_inode_check(const ax_cred *c, const ax_inode *ino, uint32_t want)
{
    ax_perm_attr a;
    if (!c || !ino) return -AX_EINVAL;
    ax_perm_attr_of(ino, &a);
    return ax_perm_check(c, &a, want);
}

int ax_perm_inode_lookup(const ax_cred *c, const ax_inode *dir)
{
    ax_perm_attr a;
    if (!c || !dir) return -AX_EINVAL;
    ax_perm_attr_of(dir, &a);
    return ax_perm_may_lookup(c, &a);
}

int ax_perm_may_exec(const ax_cred *c, const ax_inode *ino)
{
    if (!c || !ino) return -AX_EINVAL;
    if (!AX_S_ISREG(ino->mode)) return -AX_EACCES;
    return ax_perm_inode_check(c, ino, AX_MAY_EXEC);
}

static int create_common(const ax_cred *c, ax_dentry *dir, const char *name, uint32_t mode,
                         uint32_t umask, ax_dentry **out, int is_dir)
{
    ax_perm_attr d, n;
    ax_setattr sa;
    ax_dentry *nd = NULL;
    int r;
    if (!c || !dir || !dir->inode || !name) return -AX_EINVAL;
    ax_perm_attr_of(dir->inode, &d);
    r = ax_perm_may_create(c, &d);
    if (r) return r;
    /* The caller's mode is taken BEFORE the umask. Only the low 12 bits count (type bits above 07777 never
     * reach the inode: the type comes from which call this is), the umask only its low 9 bits.
     * Like Linux: mkdir ignores setuid/setgid in the request (setgid comes only from the parent directory),
     * regular files keep setuid/setgid/sticky as asked (the sticky bit on a file has no effect). */
    mode &= AX_S_PERMMASK;
    if (is_dir) mode &= ~(AX_S_ISUID | AX_S_ISGID);
    mode |= is_dir ? AX_S_IFDIR : AX_S_IFREG;
    ax_perm_new_attr(c, &d, mode, umask, &n);
    r = is_dir ? ax_vfs_mkdir(dir, name, n.mode & AX_S_PERMMASK, &nd)
               : ax_vfs_create(dir, name, n.mode, &nd);
    if (r) return r;
    /* Filesystems stamp uid/gid themselves only with a cred in hand; set owner here. */
    sa.valid = AX_ATTR_UID | AX_ATTR_GID | AX_ATTR_MODE;
    sa.uid = n.uid; sa.gid = n.gid; sa.mode = n.mode & AX_S_PERMMASK;
    sa.size = sa.atime = sa.mtime = 0;
    r = ax_vfs_setattr(nd->inode, &sa);
    if (r) { ax_dentry_put(nd); return r; }
    if (out) *out = nd; else ax_dentry_put(nd);
    return 0;
}

int ax_perm_create(const ax_cred *c, ax_dentry *dir, const char *name, uint32_t mode,
                   uint32_t umask, ax_dentry **out)
{
    return create_common(c, dir, name, mode, umask, out, 0);
}

int ax_perm_mkdir(const ax_cred *c, ax_dentry *dir, const char *name, uint32_t mode,
                  uint32_t umask, ax_dentry **out)
{
    return create_common(c, dir, name, mode, umask, out, 1);
}

int ax_perm_unlink(const ax_cred *c, ax_dentry *dir, const char *name)
{
    ax_perm_attr d, v;
    ax_dentry *victim;
    int r;
    if (!c || !dir || !dir->inode || !name) return -AX_EINVAL;
    r = ax_dentry_lookup(dir, name, &victim);
    if (r) return r;
    ax_perm_attr_of(dir->inode, &d);
    ax_perm_attr_of(victim->inode, &v);
    r = ax_perm_may_delete(c, &d, &v);
    if (!r)
        r = AX_S_ISDIR(v.mode) ? ax_vfs_rmdir(dir, name) : ax_vfs_unlink(dir, name);
    ax_dentry_put(victim);
    return r;
}

int64_t ax_perm_read(const ax_cred *c, ax_inode *ino, uint64_t off, void *buf, size_t n)
{
    int r = ax_perm_inode_check(c, ino, AX_MAY_READ);
    return r ? r : ax_vfs_read(ino, off, buf, n);
}

int64_t ax_perm_write(const ax_cred *c, ax_inode *ino, uint64_t off, const void *buf, size_t n)
{
    ax_perm_attr a;
    int64_t w;
    int r = ax_perm_inode_check(c, ino, AX_MAY_WRITE);
    if (r) return r;
    w = ax_vfs_write(ino, off, buf, n);
    if (w < 0 || n == 0) return w;
    ax_perm_attr_of(ino, &a);
    {
        uint32_t m = ax_perm_clear_priv_on_write(c, &a);
        if (m != ino->mode) {
            ax_setattr sa = { AX_ATTR_MODE, m & AX_S_PERMMASK, 0, 0, 0, 0, 0 };
            r = ax_vfs_setattr(ino, &sa);
            if (r) return r;
        }
    }
    return w;
}

int ax_perm_setattr(const ax_cred *c, ax_inode *ino, const ax_setattr *attr)
{
    ax_perm_attr a;
    ax_setattr sa;
    int r;
    if (!c || !ino || !attr) return -AX_EINVAL;
    sa = *attr;
    ax_perm_attr_of(ino, &a);
    if (sa.valid & AX_ATTR_MODE) {
        r = ax_perm_may_chmod(c, &a);
        if (r) return r;
        sa.mode = ax_perm_chmod_result(c, &a, (a.mode & AX_S_IFMT) | (sa.mode & AX_S_PERMMASK))
                  & AX_S_PERMMASK;
    }
    if (sa.valid & (AX_ATTR_UID | AX_ATTR_GID)) {
        uint32_t nu = (sa.valid & AX_ATTR_UID) ? sa.uid : (uint32_t)-1;
        uint32_t ng = (sa.valid & AX_ATTR_GID) ? sa.gid : (uint32_t)-1;
        r = ax_perm_may_chown(c, &a, nu, ng);
        if (r) return r;
        if (!ax_cred_has_cap(c, AX_CAP_CHOWN) && !(sa.valid & AX_ATTR_MODE)) {
            sa.valid |= AX_ATTR_MODE;
            sa.mode = a.mode & AX_S_PERMMASK & ~(AX_S_ISUID | AX_S_ISGID);
        } else if (!ax_cred_has_cap(c, AX_CAP_CHOWN)) {
            sa.mode &= ~(AX_S_ISUID | AX_S_ISGID);
        }
    }
    if (sa.valid & (AX_ATTR_ATIME | AX_ATTR_MTIME)) {
        r = ax_perm_may_chmod(c, &a);   /* owner or FOWNER */
        if (r) return r;
    }
    return ax_vfs_setattr(ino, &sa);
}
