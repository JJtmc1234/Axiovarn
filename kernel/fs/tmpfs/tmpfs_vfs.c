/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * tmpfs <-> VFS adapter (axfs/vfs.h API version 1). The only file that knows about the VFS.
 *
 * One ax_inode exists per live tmpfs node (cached in node->vnode). The ax_inode owns one
 * tmpfs reference, dropped in ops->release. ax_inode mode/nlink/size/uid/gid are refreshed
 * after every operation that can change them.
 */
#include <axfs/vfs.h>
#include "tmpfs.h"

#define NODE(ino) ((tmpfs_node *)(ino)->priv)

static uint8_t dt_of(uint32_t type)
{
    switch (type) {
    case TMPFS_S_IFDIR: return AX_DT_DIR;
    case TMPFS_S_IFREG: return AX_DT_REG;
    case TMPFS_S_IFLNK: return AX_DT_LNK;
    case TMPFS_S_IFCHR: return AX_DT_CHR;
    case TMPFS_S_IFBLK: return AX_DT_BLK;
    case TMPFS_S_IFIFO: return AX_DT_FIFO;
    case TMPFS_S_IFSOCK: return AX_DT_SOCK;
    default: return AX_DT_UNKNOWN;
    }
}

static void refresh(ax_inode *ino)
{
    tmpfs_statbuf st;
    tmpfs_stat(NODE(ino), &st);
    ino->mode = st.mode;
    ino->nlink = st.nlink;
    ino->uid = st.uid;
    ino->gid = st.gid;
    ino->size = st.size;
    ino->atime = st.atime;
    ino->mtime = st.mtime;
    ino->ctime = st.ctime;
    ino->rdev = st.rdev;
}

static void refresh_node(tmpfs_node *n)
{
    ax_inode *v = tmpfs_node_vnode(n);
    if (v) refresh(v);
}

/* Takes over the caller's tmpfs reference on n. Returns an ax_inode with one reference. */
static int wrap(ax_super *sb, tmpfs_node *n, ax_inode **out)
{
    ax_inode *v = tmpfs_node_vnode(n);
    if (v) {
        *out = ax_inode_get(v);
        tmpfs_release(n); /* the existing inode already owns one */
        refresh(*out);
        return 0;
    }
    tmpfs_statbuf st;
    tmpfs_stat(n, &st);
    v = ax_inode_new(sb, st.ino, st.mode);
    if (!v) {
        tmpfs_release(n);
        return -AX_ENOMEM;
    }
    v->priv = n;
    tmpfs_node_set_vnode(n, v);
    refresh(v);
    *out = v;
    return 0;
}

static int t_mount(ax_blockdev *bdev, const char *opts, ax_super *sb, ax_inode **root)
{
    (void)bdev;
    uint64_t max_bytes = 0;
    /* opts: comma separated key=value; understood: size=<bytes>[k|m|g] */
    for (const char *p = opts; p && *p;) {
        if (p[0] == 's' && p[1] == 'i' && p[2] == 'z' && p[3] == 'e' && p[4] == '=') {
            uint64_t v = 0;
            const char *q = p + 5;
            if (*q < '0' || *q > '9') return -AX_EINVAL;
            while (*q >= '0' && *q <= '9') v = v * 10 + (uint64_t)(*q++ - '0');
            if (*q == 'k' || *q == 'K') { v <<= 10; q++; }
            else if (*q == 'm' || *q == 'M') { v <<= 20; q++; }
            else if (*q == 'g' || *q == 'G') { v <<= 30; q++; }
            if (*q && *q != ',') return -AX_EINVAL;
            max_bytes = v;
            p = q;
        }
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
    tmpfs_fs *fs;
    int r = tmpfs_create_fs(max_bytes, &fs);
    if (r) return r;
    tmpfs_node *rn = tmpfs_root(fs);
    tmpfs_hold(rn);
    sb->priv = fs;
    sb->block_size = TMPFS_PAGE_SIZE;
    r = wrap(sb, rn, root);
    if (r) {
        tmpfs_destroy_fs(fs);
        sb->priv = NULL;
    }
    return r;
}

static void t_unmount(ax_super *sb)
{
    tmpfs_destroy_fs(sb->priv);
    sb->priv = NULL;
}

static int t_sync(ax_super *sb) { (void)sb; return 0; }

static int t_lookup(ax_inode *dir, const char *name, ax_inode **out)
{
    tmpfs_node *n;
    int r = tmpfs_lookup(NODE(dir), name, &n);
    if (r) return r;
    return wrap(dir->sb, n, out);
}

static int64_t t_read(ax_inode *ino, uint64_t off, void *buf, size_t n)
{
    return tmpfs_read(NODE(ino), off, buf, n);
}

static int64_t t_write(ax_inode *ino, uint64_t off, const void *buf, size_t n)
{
    int64_t r = tmpfs_write(NODE(ino), off, buf, n);
    refresh(ino);
    return r;
}

static int t_readdir(ax_inode *dir, uint64_t *cookie, ax_dirent *out)
{
    tmpfs_dirent d;
    int r = tmpfs_readdir(NODE(dir), cookie, &d);
    if (r <= 0) return r;
    out->ino = d.ino;
    out->type = dt_of(d.type);
    size_t i = 0;
    for (; d.name[i]; i++) out->name[i] = d.name[i];
    out->name[i] = 0;
    return 1;
}

typedef int (*mk_fn)(tmpfs_node *, const char *, uint32_t, tmpfs_node **);

static int t_make(ax_inode *dir, const char *name, uint32_t mode, mk_fn fn, ax_inode **out)
{
    tmpfs_node *n;
    int r = fn(NODE(dir), name, mode & 07777u, &n);
    if (r) return r;
    refresh(dir);
    return wrap(dir->sb, n, out);
}

static int t_create(ax_inode *dir, const char *name, uint32_t mode, ax_inode **out)
{
    return t_make(dir, name, mode, tmpfs_create, out);
}

static int t_mkdir(ax_inode *dir, const char *name, uint32_t mode, ax_inode **out)
{
    return t_make(dir, name, mode, tmpfs_mkdir, out);
}

static int t_mknod(ax_inode *dir, const char *name, uint32_t mode, uint64_t rdev, ax_inode **out)
{
    tmpfs_node *n;
    int r = tmpfs_mknod(NODE(dir), name, mode, rdev, &n);
    if (r) return r;
    refresh(dir);
    return wrap(dir->sb, n, out);
}

static int t_unlink(ax_inode *dir, const char *name)
{
    tmpfs_node *victim = NULL;
    int r = tmpfs_lookup(NODE(dir), name, &victim); /* hold it so nlink can be refreshed */
    if (r) return r;
    r = tmpfs_unlink(NODE(dir), name);
    if (!r) refresh_node(victim);
    tmpfs_release(victim);
    return r;
}

static int t_rmdir(ax_inode *dir, const char *name)
{
    tmpfs_node *victim = NULL;
    int r = tmpfs_lookup(NODE(dir), name, &victim);
    if (r) return r;
    r = tmpfs_rmdir(NODE(dir), name);
    if (!r) {
        refresh_node(victim);
        refresh(dir);
    }
    tmpfs_release(victim);
    return r;
}

static int t_rename(ax_inode *od, const char *on, ax_inode *nd, const char *nn)
{
    tmpfs_node *victim = NULL;
    if (tmpfs_lookup(NODE(nd), nn, &victim) != 0) victim = NULL;
    int r = tmpfs_rename(NODE(od), on, NODE(nd), nn);
    if (!r) {
        refresh(od);
        refresh(nd);
        if (victim) refresh_node(victim);
    }
    if (victim) tmpfs_release(victim);
    return r;
}

static int t_symlink(ax_inode *dir, const char *name, const char *target, ax_inode **out)
{
    tmpfs_node *n;
    int r = tmpfs_symlink(NODE(dir), name, target, &n);
    if (r) return r;
    refresh(dir);
    return wrap(dir->sb, n, out);
}

static int t_link(ax_inode *dir, const char *name, ax_inode *target)
{
    int r = tmpfs_link(NODE(dir), name, NODE(target));
    if (!r) {
        refresh(dir);
        refresh(target);
    }
    return r;
}

static int t_setattr(ax_inode *ino, const ax_setattr *a)
{
    tmpfs_node *n = NODE(ino);
    tmpfs_statbuf st;
    tmpfs_stat(n, &st);
    if (a->valid & AX_ATTR_MODE) tmpfs_chmod(n, a->mode & 07777u); /* type bits stay */
    if (a->valid & (AX_ATTR_UID | AX_ATTR_GID))
        tmpfs_chown(n, (a->valid & AX_ATTR_UID) ? a->uid : st.uid,
                    (a->valid & AX_ATTR_GID) ? a->gid : st.gid);
    unsigned f = ((a->valid & AX_ATTR_ATIME) ? 1u : 0u) | ((a->valid & AX_ATTR_MTIME) ? 2u : 0u);
    if (f) tmpfs_utimes(n, f, a->atime, a->mtime);
    refresh(ino);
    return 0;
}

static int64_t t_readlink(ax_inode *ino, char *buf, size_t n)
{
    return tmpfs_readlink(NODE(ino), buf, n);
}

static int t_truncate(ax_inode *ino, uint64_t size)
{
    int r = tmpfs_truncate(NODE(ino), size);
    refresh(ino);
    return r;
}

static int t_stat(ax_inode *ino, ax_vfs_stat_t *out)
{
    tmpfs_statbuf st;
    tmpfs_stat(NODE(ino), &st);
    out->ino = st.ino;
    out->mode = st.mode;
    out->nlink = st.nlink;
    out->uid = st.uid;
    out->gid = st.gid;
    out->size = st.size;
    out->blocks = st.blocks * (TMPFS_PAGE_SIZE / 512);
    out->atime = st.atime;
    out->mtime = st.mtime;
    out->ctime = st.ctime;
    out->rdev = st.rdev;
    /* out->dev is filled by the VFS */
    return 0;
}

static void t_release(ax_inode *ino)
{
    tmpfs_node *n = NODE(ino);
    tmpfs_node_set_vnode(n, NULL);
    ino->priv = NULL;
    tmpfs_release(n); /* frees the node if it is unlinked */
}

const ax_fs_ops tmpfs_vfs_ops = {
    .mount = t_mount, .unmount = t_unmount, .sync = t_sync,
    .lookup = t_lookup, .read = t_read, .write = t_write, .readdir = t_readdir,
    .create = t_create, .mkdir = t_mkdir, .unlink = t_unlink, .rmdir = t_rmdir,
    .rename = t_rename, .symlink = t_symlink, .mknod = t_mknod, .link = t_link, .setattr = t_setattr, .readlink = t_readlink,
    .truncate = t_truncate, .stat = t_stat, .release = t_release,
};

static ax_fs_type tmpfs_type = {
    .name = "tmpfs",
    .flags = AX_FS_NODEV,
    .ops = &tmpfs_vfs_ops,
};

/* Call once during VFS init. */
int tmpfs_register(void)
{
    return ax_vfs_register_fs(&tmpfs_type);
}
