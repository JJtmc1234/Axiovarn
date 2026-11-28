/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sockfs.c - the socket filesystem object and socketpair (T033 S1, owner L10-W01).
 * Implements docs/SOCKET-DESIGN.md 1.1-1.4 (object model, creation, rollback), 1.11, 4.2-4.4.
 * Copies the pipefs pattern (SOURCE-READING kernel/fs/pipefs/pipefs.c): an internal ax_super that is never mounted,
 * one S_IFSOCK inode per endpoint, an anonymous dentry per inode, ax_fd_open. */
#include "sock_internal.h"
#include "sockfs.h"

#define SOCKFS_DEV 0x736f636b00000000ULL   /* "sock" in the high word; reserved in vfs.h, registry row = L07 R9 */

/* Hooks that later slices replace. Weak so S1 builds and tests alone. */
__attribute__((weak)) void ax_net_raise_sigpipe(void) { }
__attribute__((weak)) void ax_sock_scm_flush(struct ax_sock *s) { (void)s; }
__attribute__((weak)) const struct ax_sock_type_ops ax_sock_dgram_ops = { 0 };

static const struct ax_sock_type_ops *type_ops(int type)
{
    if (type == AX_SOCK_STREAM) return &ax_sock_stream_ops;
    if (type == AX_SOCK_DGRAM && ax_sock_dgram_ops.init) return &ax_sock_dgram_ops;
    return NULL;
}

static uint64_t next_ino = 1;
static ax_fs_type sockfs_type = { .name = "sockfs", .flags = AX_FS_NODEV, .ops = &ax_sockfs_ops };
static ax_super sockfs_sb;

static ax_super *sockfs_super(void)
{
    if (!sockfs_sb.ops) {
        sockfs_sb.type = &sockfs_type;
        sockfs_sb.ops = &ax_sockfs_ops;
        sockfs_sb.block_size = 4096;
        sockfs_sb.dev = SOCKFS_DEV;
    }
    return &sockfs_sb;
}

struct ax_sock *ax_sock_of_inode(ax_inode *ino)
{
    if (!ino || !ino->sb || ino->sb->ops != &ax_sockfs_ops) return NULL;
    return ino->priv;
}

/* AX_SOCK_SMP_TODO: ax_fd_get is a borrowed pointer, safe only while nothing can close the fd concurrently (single CPU, no
 * preemption of a closer). L07's locking stage 3 (agent/L07-W04-s3) requires ax_fd_get_ref for lookups held across a block. */
int ax_sock_of_fd(ax_fdtable *t, int fd, struct ax_sock **out)
{
    ax_file *f = ax_fd_get(t, fd);
    if (!f) return -AX_EBADF;
    struct ax_sock *s = ax_sock_of_inode(f->dentry ? f->dentry->inode : NULL);
    if (!s) return -AX_ENOTSOCK;
    *out = s;
    return 0;
}

/* ---- endpoint lifetime ---- */

static void sock_free(struct ax_sock *s)
{
    if (s->tops && s->tops->release) s->tops->release(s);
    ax_free(s);
}

static void pair_unref(struct ax_sockpair *p)
{
    if (__atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL) == 0) ax_free(p);
}

/* Last reference to the endpoint's inode: detach from the peer, tell it, free. The peer's wait
 * channels live in the pair, which we still hold until the wakes are done (design 1.3, 4.4). */
static void s_release(ax_inode *ino)
{
    struct ax_sock *s = ino->priv;
    struct ax_sockpair *p;
    uint64_t fl;
    int had_peer = 0, peer_side = 0;
    if (!s) return;
    p = s->pair;
    ax_sock_scm_flush(s);                    /* S4: drop in-flight files queued here; no lock held */
    ax_net_lock_irqsave(&p->lock, &fl);
    if (s->peer) {
        struct ax_sock *q = s->peer;
        had_peer = 1;
        peer_side = q->side;
        q->peer = NULL;
        AXN_STORE(q->rx_eof, 1);
        AXN_STORE(q->tx_closed, 1);
        if (s->type == AX_SOCK_STREAM && s->rcount) AXN_STORE(q->err, AX_ECONNRESET); /* unread data: reset (Linux, W02 oracle) */
        s->peer = NULL;
    }
    ax_net_unlock_irqrestore(&p->lock, fl);
    if (had_peer) {
        ax_wake(&p->rchan[peer_side]);
        ax_wake(&p->wchan[peer_side]);
    }
    ino->priv = NULL;
    sock_free(s);
    pair_unref(p);
}

/* ---- VFS ops ---- */

static int64_t s_read(ax_inode *ino, uint64_t off, void *buf, size_t n)
{
    struct ax_sock *s = ax_sock_of_inode(ino);
    (void)off;
    if (!s) return -AX_ENOTSOCK;
    return s->tops->recv(s, buf, n, 0);
}

static int64_t s_write(ax_inode *ino, uint64_t off, const void *buf, size_t n)
{
    struct ax_sock *s = ax_sock_of_inode(ino);
    int64_t r;
    (void)off;
    if (!s) return -AX_ENOTSOCK;
    r = s->tops->send(s, buf, n, 0);
    return r;
}

static int s_stat(ax_inode *ino, ax_vfs_stat_t *out)
{
    struct ax_sock *s = ax_sock_of_inode(ino);
    out->ino = ino->ino;
    out->mode = ino->mode;
    out->nlink = ino->nlink;
    out->uid = ino->uid;
    out->gid = ino->gid;
    out->size = 0;
    out->blocks = 0;
    out->atime = ino->atime;
    out->mtime = ino->mtime;
    out->ctime = ino->ctime;
    out->rdev = 0;
    return s ? 0 : -AX_ENOTSOCK;
}

static int s_setflags(ax_inode *ino, uint32_t flags)
{
    struct ax_sock *s = ax_sock_of_inode(ino);
    if (!s) return 0;
    s->nonblock = (flags & AX_O_NONBLOCK) != 0;
    return 0;
}

const ax_fs_ops ax_sockfs_ops = {
    .read = s_read, .write = s_write, .stat = s_stat, .setflags = s_setflags, .release = s_release,
};

/* ---- creation ---- */

static struct ax_sock *sock_new(struct ax_sockpair *p, int side, int type, const struct ax_sock_type_ops *ops, int nb)
{
    struct ax_sock *s = ax_alloc(sizeof *s);
    if (!s) return NULL;
    s->pair = p;
    s->side = side;
    s->type = type;
    s->tops = ops;
    s->nonblock = nb;
    s->sndbuf = s->rcvbuf = 212992;           /* Linux default, W02 oracle */
    if (ops->init(s) < 0) {
        ax_free(s);
        return NULL;
    }
    return s;
}

static ax_inode *sock_inode(struct ax_sock *s)
{
    ax_inode *i = ax_inode_new(sockfs_super(), next_ino++, AX_S_IFSOCK | 0777);
    if (!i) return NULL;
    i->priv = s;
    i->nlink = 1;
    s->inode = i;
    return i;
}

int ax_net_socketpair(ax_fdtable *t, int domain, int type, int protocol, unsigned flags, int kfds[2])
{
    int base, nb, cx, rc, fd0, fd1;
    const struct ax_sock_type_ops *ops;
    struct ax_sockpair *p;
    struct ax_sock *s0, *s1;
    ax_inode *i0, *i1;
    ax_dentry *d0, *d1;

    if (!t || !kfds || flags) return -AX_EINVAL;
    if (domain != AX_AF_UNIX) return -AX_EAFNOSUPPORT;
    if (type & ~(AX_SOCK_TYPE_MASK | AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC)) return -AX_EINVAL;
    base = type & AX_SOCK_TYPE_MASK;
    nb = (type & AX_SOCK_NONBLOCK) != 0;
    cx = (type & AX_SOCK_CLOEXEC) != 0;
    ops = type_ops(base);
    if (!ops) return -AX_ESOCKTNOSUPPORT;
    if (protocol != 0) return -AX_EPROTONOSUPPORT;

    p = ax_alloc(sizeof *p);
    if (!p) return -AX_ENOMEM;
    p->refs = 2;
    s0 = sock_new(p, 0, base, ops, nb);
    s1 = s0 ? sock_new(p, 1, base, ops, nb) : NULL;
    if (!s1) {
        if (s0) sock_free(s0);
        ax_free(p);
        return -AX_ENOMEM;
    }
    s0->peer = s1;
    s1->peer = s0;

    i0 = sock_inode(s0);
    if (!i0) { sock_free(s0); sock_free(s1); ax_free(p); return -AX_ENOMEM; }
    i1 = sock_inode(s1);
    if (!i1) {
        s0->peer = NULL;                      /* i0's release must not treat s1 as live */
        sock_free(s1);
        p->refs = 1;
        ax_inode_put(i0);                     /* frees s0 and p */
        return -AX_ENOMEM;
    }
    d0 = ax_dentry_new(NULL, "", i0);         /* owns i0 */
    d1 = d0 ? ax_dentry_new(NULL, "", i1) : NULL;
    if (!d0 || !d1) {
        if (d0) ax_dentry_put(d0); else ax_inode_put(i0);
        ax_inode_put(i1);
        return -AX_ENOMEM;                    /* both releases run: each pair_unref, last frees p */
    }
    fd0 = ax_fd_open(t, d0, AX_O_RDWR | (nb ? AX_O_NONBLOCK : 0));
    fd1 = fd0 < 0 ? fd0 : ax_fd_open(t, d1, AX_O_RDWR | (nb ? AX_O_NONBLOCK : 0));
    ax_dentry_put(d0);                        /* the open files hold their own references */
    ax_dentry_put(d1);
    if (fd0 < 0) return fd0;
    if (fd1 < 0) {
        ax_fd_close(t, fd0);
        return fd1;
    }
    if (cx) {
        ax_fd_set_cloexec(t, fd0, 1);
        ax_fd_set_cloexec(t, fd1, 1);
    }
    rc = 0;
    kfds[0] = fd0;
    kfds[1] = fd1;
    return rc;
}

/* ---- descriptor level helpers ---- */

int64_t ax_net_stream_send(ax_fdtable *t, int fd, const void *buf, size_t n, unsigned msg_flags)
{
    struct ax_sock *s;
    int rc = ax_sock_of_fd(t, fd, &s);
    if (rc < 0) return rc;
    return s->tops->send(s, buf, n, msg_flags);
}

int64_t ax_net_stream_recv(ax_fdtable *t, int fd, void *buf, size_t n, unsigned msg_flags)
{
    struct ax_sock *s;
    int rc = ax_sock_of_fd(t, fd, &s);
    if (rc < 0) return rc;
    return s->tops->recv(s, buf, n, msg_flags);
}
