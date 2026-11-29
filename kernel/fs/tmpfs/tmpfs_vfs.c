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

/* Mount options (comma separated; see docs/fs/TMPFS.md):
 *   size=N[k|m|g]        data page limit, 0 = unlimited (default)
 *   nr_inodes=N[k|m|g]   node limit, 0 = unlimited (default)
 *   mode=OCT             permission bits of the root directory, 0..07777 (default 0755)
 *   uid=N gid=N          owner of the root directory (default 0)
 * Bad values (empty, non numeric, overflow, mode over 07777) are -EINVAL, and so is any unknown key
 * ("bogus=1", "size" without '=', "SIZE=1"). Accepted and ignored here: empty tokens, nocase (the VFS handles
 * it) and the generic mount tokens (ax_vfs_opt_is_generic), because mount() passes the whole string. */
struct topts {
    int has_size, has_inodes, has_mode, has_uid, has_gid;
    uint64_t size, inodes;
    uint32_t mode, uid, gid;
};

static int tok_is(const char *p, const char *key, const char **val)
{
    while (*key && *p == *key) { p++; key++; }
    if (*key) return 0;
    *val = p;
    return 1;
}

/* digits with an optional k/m/g suffix (suffix allowed when scaled != 0); the number must end at ',' or NUL */
static int parse_num(const char *q, int scaled, uint64_t maxv, uint64_t *out, const char **end)
{
    uint64_t v = 0;
    if (*q < '0' || *q > '9') return -AX_EINVAL;
    while (*q >= '0' && *q <= '9') {
        uint64_t d = (uint64_t)(*q++ - '0');
        if (v > (UINT64_MAX - d) / 10) return -AX_EINVAL;
        v = v * 10 + d;
    }
    if (scaled) {
        int sh = (*q == 'k' || *q == 'K') ? 10 : (*q == 'm' || *q == 'M') ? 20 : (*q == 'g' || *q == 'G') ? 30 : 0;
        if (sh) {
            if (v > (UINT64_MAX >> sh)) return -AX_EINVAL;
            v <<= sh;
            q++;
        }
    }
    if (*q && *q != ',') return -AX_EINVAL;
    if (v > maxv) return -AX_EINVAL;
    *out = v;
    *end = q;
    return 0;
}

static int parse_opts(const char *opts, struct topts *o)
{
    const char *val, *end;
    uint64_t v;
    int r;
    for (const char *p = opts; p && *p;) {
        if (tok_is(p, "size=", &val)) {
            if ((r = parse_num(val, 1, UINT64_MAX - 4095, &o->size, &end)) != 0) return r;
            o->has_size = 1;
        } else if (tok_is(p, "nr_inodes=", &val)) {
            if ((r = parse_num(val, 1, UINT64_MAX, &o->inodes, &end)) != 0) return r;
            o->has_inodes = 1;
        } else if (tok_is(p, "mode=", &val)) {
            /* octal: reuse the decimal scanner on the digits only after checking they are 0-7 */
            const char *q = val;
            if (*q < '0' || *q > '7') return -AX_EINVAL;
            v = 0;
            while (*q >= '0' && *q <= '7') { v = v * 8 + (uint64_t)(*q++ - '0'); if (v > 07777) return -AX_EINVAL; }
            if (*q && *q != ',') return -AX_EINVAL;
            o->mode = (uint32_t)v; o->has_mode = 1;
        } else if (tok_is(p, "uid=", &val)) {
            if ((r = parse_num(val, 0, 0xffffffffu, &v, &end)) != 0) return r;
            o->uid = (uint32_t)v; o->has_uid = 1;
        } else if (tok_is(p, "gid=", &val)) {
            if ((r = parse_num(val, 0, 0xffffffffu, &v, &end)) != 0) return r;
            o->gid = (uint32_t)v; o->has_gid = 1;
        } else {
            size_t n = 0;
            while (p[n] && p[n] != ',') n++;
            /* known no-ops: empty tokens, "nocase" (the VFS handles it) and the generic mount tokens */
            int known = n == 0 || (n == 6 && p[0] == 'n' && p[1] == 'o' && p[2] == 'c' && p[3] == 'a' && p[4] == 's' && p[5] == 'e') ||
                        ax_vfs_opt_is_generic(p, n);
            if (!known) return -AX_EINVAL;
        }
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
    return 0;
}

static int t_mount(ax_blockdev *bdev, const char *opts, ax_super *sb, ax_inode **root)
{
    (void)bdev;
    struct topts o = { 0 };
    int r = parse_opts(opts, &o);
    if (r) return r;
    tmpfs_fs *fs;
    r = tmpfs_create_fs_ex(o.has_size ? o.size : 0, o.has_inodes ? o.inodes : 0, &fs);
    if (r) return r;
    tmpfs_node *rn = tmpfs_root(fs);
    if (o.has_mode) tmpfs_chmod(rn, o.mode);
    if (o.has_uid || o.has_gid) {
        tmpfs_statbuf st;
        tmpfs_stat(rn, &st);
        tmpfs_chown(rn, o.has_uid ? o.uid : st.uid, o.has_gid ? o.gid : st.gid);
    }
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

/* Remount: only the options present change (size=, nr_inodes=, and the root's mode/uid/gid). All or nothing:
 * a size or inode limit below the current use is -EINVAL and nothing changes. */
static int t_remount(ax_super *sb, const char *opts)
{
    struct topts o = { 0 };
    int r = parse_opts(opts, &o);
    if (r) return r;
    tmpfs_fs *fs = sb->priv;
    if ((r = tmpfs_set_limits(fs, o.has_size, o.size, o.has_inodes, o.inodes)) != 0) return r;
    tmpfs_node *rn = tmpfs_root(fs);
    if (o.has_mode) tmpfs_chmod(rn, o.mode);
    if (o.has_uid || o.has_gid) {
        tmpfs_statbuf st;
        tmpfs_stat(rn, &st);
        tmpfs_chown(rn, o.has_uid ? o.uid : st.uid, o.has_gid ? o.gid : st.gid);
    }
    {
        ax_inode *ri = tmpfs_node_vnode(rn);
        if (ri) refresh(ri);
    }
    return 0;
}

static void t_unmount(ax_super *sb)
{
    tmpfs_destroy_fs(sb->priv);
    sb->priv = NULL;
}

static int t_sync(ax_super *sb) { (void)sb; return 0; }


/* ---- NOCASE superblocks (mount option "nocase"): ASCII folding, stored spelling kept ----
 * The VFS caches by folded name but calls these ops with whatever spelling the caller typed, so the
 * ops resolve it themselves: an exact match wins, otherwise exactly one folded match is used (with
 * its stored spelling); two entries that differ only by case make the typed name ambiguous. */
static int nocase(const ax_inode *dir) { return (dir->sb->flags & AX_SB_NOCASE) != 0; }

static char fold(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int fold_eq(const char *a, const char *b)
{
    while (*a && fold(*a) == fold(*b)) {
        a++;
        b++;
    }
    return *a == *b;
}

/* Number of entries of dir that match name (exact match: 1). *stored gets the stored spelling of
 * the first match. */
static int nc_match(ax_inode *dir, const char *name, char *stored)
{
    tmpfs_node *x;
    size_t len = 0;
    while (name[len]) len++;
    if (len > TMPFS_NAME_MAX) {
        stored[0] = 0;
        return 0;
    }
    for (size_t i = 0; i <= len; i++) stored[i] = name[i];
    if (tmpfs_lookup(NODE(dir), name, &x) == 0) {
        tmpfs_release(x);
        return 1;
    }
    int n = 0;
    uint64_t cookie = 0;
    tmpfs_dirent d;
    while (tmpfs_readdir(NODE(dir), &cookie, &d) == 1) {
        if ((d.name[0] == '.' && (d.name[1] == 0 || (d.name[1] == '.' && d.name[2] == 0))) ||
            !fold_eq(name, d.name))
            continue;
        if (n++ == 0)
            for (size_t i = 0;; i++) {
                stored[i] = d.name[i];
                if (!d.name[i]) break;
            }
    }
    return n;
}

/* Resolve an existing name of dir to the name tmpfs should be given: *use is name itself on a
 * case-sensitive superblock, an exact match, or an over-long name (tmpfs reports that error), and
 * the stored spelling (in buf) for a single folded match. -ENOENT if missing or ambiguous. */
static int nc_resolve(ax_inode *dir, const char *name, char *buf, const char **use)
{
    *use = name;
    if (!nocase(dir)) return 0;
    int n = nc_match(dir, name, buf);
    if (n == 1) {
        *use = buf;
        return 0;
    }
    if (n == 0 && buf[0] == 0) return 0; /* over-long name: tmpfs rejects it */
    return -TMPFS_ENOENT;
}

/* New name: -EEXIST when any entry (exact or folded) already carries it. */
static int nc_free(ax_inode *dir, const char *name)
{
    char tmp[TMPFS_NAME_MAX + 1];
    if (!nocase(dir)) return 0;
    return nc_match(dir, name, tmp) > 0 ? -TMPFS_EEXIST : 0;
}

static int t_lookup(ax_inode *dir, const char *name, ax_inode **out)
{
    tmpfs_node *n;
    char buf[TMPFS_NAME_MAX + 1];
    const char *nm;
    int r = nc_resolve(dir, name, buf, &nm);
    if (r) return r;
    r = tmpfs_lookup(NODE(dir), nm, &n);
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

/* Wraps a node that was just created under name in dir. If the wrapper cannot be allocated the
 * creation is undone, so a failed call leaves no entry behind (a retry must not see EEXIST). */
static int wrap_new(ax_inode *dir, const char *name, tmpfs_node *n, int is_dir, ax_inode **out)
{
    refresh(dir);
    int r = wrap(dir->sb, n, out);
    if (r) {
        if (is_dir) tmpfs_rmdir(NODE(dir), name);
        else tmpfs_unlink(NODE(dir), name);
        refresh(dir);
    }
    return r;
}

typedef int (*mk_fn)(tmpfs_node *, const char *, uint32_t, tmpfs_node **);

static int t_make(ax_inode *dir, const char *name, uint32_t mode, mk_fn fn, ax_inode **out)
{
    tmpfs_node *n;
    int r = nc_free(dir, name);
    if (r) return r;
    r = fn(NODE(dir), name, mode & 07777u, &n);
    if (r) return r;
    return wrap_new(dir, name, n, fn == tmpfs_mkdir, out);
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
    int r = nc_free(dir, name);
    if (r) return r;
    r = tmpfs_mknod(NODE(dir), name, mode, rdev, &n);
    if (r) return r;
    return wrap_new(dir, name, n, 0, out);
}

static int t_unlink(ax_inode *dir, const char *name)
{
    tmpfs_node *victim = NULL;
    char buf[TMPFS_NAME_MAX + 1];
    const char *nm;
    int r = nc_resolve(dir, name, buf, &nm);
    if (r) return r;
    r = tmpfs_lookup(NODE(dir), nm, &victim); /* hold it so nlink can be refreshed */
    if (r) return r;
    r = tmpfs_unlink(NODE(dir), nm);
    if (!r) refresh_node(victim);
    tmpfs_release(victim);
    return r;
}

static int t_rmdir(ax_inode *dir, const char *name)
{
    tmpfs_node *victim = NULL;
    char buf[TMPFS_NAME_MAX + 1];
    const char *nm;
    int r = nc_resolve(dir, name, buf, &nm);
    if (r) return r;
    r = tmpfs_lookup(NODE(dir), nm, &victim);
    if (r) return r;
    r = tmpfs_rmdir(NODE(dir), nm);
    if (!r) {
        refresh_node(victim);
        refresh(dir);
    }
    tmpfs_release(victim);
    return r;
}

static int t_rename(ax_inode *od, const char *on, ax_inode *nd, const char *nn)
{
    tmpfs_node *victim = NULL, *src = NULL;
    char sbuf[TMPFS_NAME_MAX + 1], dbuf[TMPFS_NAME_MAX + 1];
    const char *sn, *dn = nn;
    int r = nc_resolve(od, on, sbuf, &sn);
    if (r) return r;
    if (nocase(nd) && nc_match(nd, nn, dbuf) == 1 && dbuf[0]) {
        /* The destination spelling matches an existing entry: replace that entry under its stored
         * name, unless it is the source itself (a case-only rename stores the new spelling). */
        if (tmpfs_lookup(NODE(od), sn, &src) == 0) {
            tmpfs_node *dst;
            if (tmpfs_lookup(NODE(nd), dbuf, &dst) == 0) {
                if (dst != src) dn = dbuf;
                tmpfs_release(dst);
            }
            tmpfs_release(src);
        }
    }
    if (tmpfs_lookup(NODE(nd), dn, &victim) != 0) victim = NULL;
    r = tmpfs_rename(NODE(od), sn, NODE(nd), dn);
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
    int r = nc_free(dir, name);
    if (r) return r;
    r = tmpfs_symlink(NODE(dir), name, target, &n);
    if (r) return r;
    return wrap_new(dir, name, n, 0, out);
}

static int t_link(ax_inode *dir, const char *name, ax_inode *target)
{
    int r = nc_free(dir, name);
    if (r) return r;
    r = tmpfs_link(NODE(dir), name, NODE(target));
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

/* fallocate: mode 0 and FALLOC_FL_KEEP_SIZE (1) are real preallocation; hole punching and the
 * other modes are not implemented (-EOPNOTSUPP). */
static int t_fallocate(ax_inode *ino, int mode, uint64_t off, uint64_t len)
{
    if (mode & ~1) return -AX_EOPNOTSUPP;
    int r = tmpfs_fallocate(NODE(ino), mode & 1, off, len);
    refresh(ino);
    return r;
}

#define TMPFS_MAGIC 0x01021994
/* Without a size= limit the page and inode limits are not enforced; df still needs numbers, so
 * report the used amount plus a fixed 1 TiB of pages and 1 Mi inodes as "free". */
#define TMPFS_NOLIMIT_PAGES (1ULL << 28)
#define TMPFS_NOLIMIT_INODES (1ULL << 20)

static int t_statfs(ax_super *sb, struct ax_statfs *out)
{
    tmpfs_fs *fs = sb->priv;
    uint64_t used = tmpfs_used_pages(fs), max = tmpfs_max_pages(fs), nodes = tmpfs_node_count(fs);
    uint64_t total = max ? max : used + TMPFS_NOLIMIT_PAGES;
    uint64_t free_pages = total > used ? total - used : 0;
    out->f_type = TMPFS_MAGIC;
    out->f_bsize = TMPFS_PAGE_SIZE;
    out->f_frsize = TMPFS_PAGE_SIZE;
    out->f_blocks = (int64_t)total;
    out->f_bfree = (int64_t)free_pages;
    out->f_bavail = (int64_t)free_pages;
    uint64_t maxi = tmpfs_max_inodes(fs);
    out->f_files = (int64_t)(maxi ? maxi : nodes + TMPFS_NOLIMIT_INODES);
    out->f_ffree = (int64_t)(maxi ? (maxi > nodes ? maxi - nodes : 0) : TMPFS_NOLIMIT_INODES);
    out->f_namelen = TMPFS_NAME_MAX;
    return 0;
}

/* Files and directories are always ready for what the open mode allows (memory backed, never blocks). */
static unsigned t_poll(ax_inode *ino, ax_file *file, unsigned events, struct ax_poll_table *pt)
{
    (void)ino;
    (void)pt;
    unsigned acc = file->flags & AX_VFS_O_ACCMODE, r = 0;
    if (acc != AX_O_WRONLY) r |= events & (AX_POLLIN | AX_POLLRDNORM);
    if (acc != AX_O_RDONLY) r |= events & (AX_POLLOUT | AX_POLLWRNORM);
    return r;
}

const ax_fs_ops tmpfs_vfs_ops = {
    .mount = t_mount, .unmount = t_unmount, .sync = t_sync,
    .lookup = t_lookup, .read = t_read, .write = t_write, .readdir = t_readdir,
    .create = t_create, .mkdir = t_mkdir, .unlink = t_unlink, .rmdir = t_rmdir,
    .rename = t_rename, .symlink = t_symlink, .mknod = t_mknod, .link = t_link, .setattr = t_setattr, .readlink = t_readlink,
    .truncate = t_truncate, .stat = t_stat, .release = t_release,
    .fallocate = t_fallocate, .statfs = t_statfs, .poll = t_poll, .remount = t_remount,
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
