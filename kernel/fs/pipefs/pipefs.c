/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn pipefs. Original code, freestanding C. See pipefs.h for the semantics. */
#include "pipefs.h"

enum { K_ROOT = 1, K_NODE, K_END };

typedef struct pipe pipe_t;
struct pipe {
    uint8_t *buf;
    size_t cap, head, count;
    uint32_t readers, writers, refs;
    uint64_t rgen, wgen;            /* bumped on every reader/writer open: FIFO open handshake */
    char rchan, wchan, ochan;       /* wait channels (only their addresses matter) */
};

typedef struct pnode pnode;
typedef struct pfs pfs_t;

struct pnode {
    int kind;                       /* K_NODE, must stay first */
    pnode *next;
    char name[AX_NAME_MAX + 1];
    uint64_t ino;
    uint32_t nlink;                 /* 0 or 1 (no hard links) */
    uint32_t mode;
    pipe_t *p;
    ax_inode *vnode;
    pfs_t *fs;
};

struct pfs {
    int kind;                       /* K_ROOT, must stay first */
    uint64_t next_ino;
    size_t capacity;
    pnode *nodes;
};

typedef struct pend {
    int kind;                       /* K_END, must stay first */
    pipe_t *p;
    int canread, canwrite;
    int nonblock;
    uint64_t wgen0;                 /* p->wgen before this end counted itself: POLLHUP only after a writer came and went */
} pend;

#define KIND(ino) (*(int *)(ino)->priv)

/* Conditions for ax_wait_until (they run with IRQs off, so they are plain loads and compares: no
 * locks, no calls). true when the sleeper need not sleep (or must re-check). */
static int read_ready(void *a)
{
    pipe_t *p = a;
    return p->count > 0 || p->writers == 0;
}

typedef struct wctx { pipe_t *p; size_t need; } wctx;

static int write_ready(void *a)
{
    wctx *c = a;
    return c->p->readers == 0 || c->p->cap - c->p->count >= c->need;
}

typedef struct octx { pipe_t *p; int reader; uint64_t gen; } octx;

static int open_ready(void *a)
{
    octx *c = a;
    pipe_t *p = c->p;
    return c->reader ? (p->writers > 0 || p->wgen != c->gen)
                     : (p->readers > 0 || p->rgen != c->gen);
}

static void mcopy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--) *dp++ = *sp++;
}

static size_t slen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

/* ---- pipe object ---- */

static pipe_t *pipe_new(size_t cap)
{
    pipe_t *p = ax_alloc(sizeof *p);
    if (!p) return NULL;
    p->buf = ax_alloc(cap);
    if (!p->buf) {
        ax_free(p);
        return NULL;
    }
    p->cap = cap;
    return p;
}

static void pipe_unref(pipe_t *p)
{
    if (--p->refs == 0) {
        ax_free(p->buf);
        ax_free(p);
    }
}

static void ring_put(pipe_t *p, const uint8_t *src, size_t n)
{
    size_t tail = (p->head + p->count) % p->cap;
    size_t first = p->cap - tail < n ? p->cap - tail : n;
    mcopy(p->buf + tail, src, first);
    mcopy(p->buf, src + first, n - first);
    p->count += n;
}

static void ring_get(pipe_t *p, uint8_t *dst, size_t n)
{
    size_t first = p->cap - p->head < n ? p->cap - p->head : n;
    mcopy(dst, p->buf + p->head, first);
    mcopy(dst + first, p->buf, n - first);
    p->head = (p->head + n) % p->cap;
    p->count -= n;
}

/* ---- ends ---- */

/* Creates an end inode. Counts the end on p only after everything succeeded. */
static int end_new(ax_super *sb, pipe_t *p, int rd, int wr, int nonblock, uint64_t ino, ax_inode **out)
{
    pend *e = ax_alloc(sizeof *e);
    if (!e) return -AX_ENOMEM;
    e->kind = K_END;
    e->p = p;
    e->canread = rd;
    e->canwrite = wr;
    e->nonblock = nonblock;
    e->wgen0 = p->wgen;
    ax_inode *i = ax_inode_new(sb, ino, AX_S_IFIFO | (rd ? 0400 : 0) | (wr ? 0200 : 0));
    if (!i) {
        ax_free(e);
        return -AX_ENOMEM;
    }
    i->priv = e;
    i->nlink = 1;
    p->refs++;
    if (wr) {
        p->writers++;
        p->wgen++;
    }
    if (rd) {
        p->readers++;
        p->rgen++;
    }
    *out = i;
    return 0;
}

static void end_release(ax_inode *ino)
{
    pend *e = ino->priv;
    pipe_t *p = e->p;
    if (e->canwrite) {
        p->writers--;
        ax_wake(&p->rchan); /* readers see EOF */
    }
    if (e->canread) {
        p->readers--;
        ax_wake(&p->wchan); /* writers see EPIPE */
    }
    ax_free(e);
    ino->priv = NULL;
    pipe_unref(p);
}

static pfs_t *fs_of(ax_super *sb) { return sb->priv; }

int pipefs_pipe(ax_super *sb, uint32_t flags, ax_inode **rd, ax_inode **wr)
{
    if (!sb || sb->ops == NULL || sb->priv == NULL) return -AX_EINVAL;
    pfs_t *fs = fs_of(sb);
    int nb = (flags & AX_O_NONBLOCK) != 0;
    pipe_t *p = pipe_new(fs->capacity);
    if (!p) return -AX_ENOMEM;
    ax_inode *r, *w;
    uint64_t ino = fs->next_ino++;
    int rc = end_new(sb, p, 1, 0, nb, ino, &r);
    if (rc) {
        ax_free(p->buf);
        ax_free(p);
        return rc;
    }
    rc = end_new(sb, p, 0, 1, nb, ino, &w);
    if (rc) {
        ax_inode_put(r); /* last reference on p: frees it */
        return rc;
    }
    *rd = r;
    *wr = w;
    return 0;
}

extern const ax_fs_ops pipefs_ops;
static ax_fs_type pipefs_type; /* defined below */

/* Internal superblock for pipe2: never mounted, lives for the whole run. */
static pfs_t anon_fs = { K_ROOT, 1, PIPEFS_DEFAULT_CAPACITY, NULL };
static ax_super anon_sb;

static ax_super *anon_super(void)
{
    if (!anon_sb.ops) {
        anon_sb.type = &pipefs_type;
        anon_sb.ops = &pipefs_ops;
        anon_sb.priv = &anon_fs;
        anon_sb.block_size = PIPEFS_PIPE_BUF;
        anon_sb.dev = 0x7069706500000000ULL; /* "pipe" in the high word: no clash with VFS ids */
    }
    return &anon_sb;
}

int ax_pipefs_pipe2(ax_fdtable *t, int kfds[2], unsigned flags)
{
    if (!t || !kfds) return -AX_EINVAL;
    if (flags & ~(AX_O_CLOEXEC | AX_O_NONBLOCK)) return -AX_EINVAL;
    uint32_t nb = flags & AX_O_NONBLOCK;
    ax_inode *r, *w;
    int rc = pipefs_pipe(anon_super(), nb, &r, &w);
    if (rc) return rc;
    ax_dentry *dr = ax_dentry_new(NULL, "", r); /* each dentry owns one inode reference */
    ax_dentry *dw = dr ? ax_dentry_new(NULL, "", w) : NULL;
    if (!dr || !dw) {
        if (dr) ax_dentry_put(dr); else ax_inode_put(r);
        ax_inode_put(w);
        return -AX_ENOMEM;
    }
    int fr = ax_fd_open(t, dr, AX_O_RDONLY | nb);
    int fw = fr < 0 ? fr : ax_fd_open(t, dw, AX_O_WRONLY | nb);
    ax_dentry_put(dr); /* the open files hold their own references */
    ax_dentry_put(dw);
    if (fr < 0) return fr;
    if (fw < 0) {
        ax_fd_close(t, fr); /* undo the first descriptor */
        return fw;
    }
    if (flags & AX_O_CLOEXEC) {
        ax_fd_set_cloexec(t, fr, 1);
        ax_fd_set_cloexec(t, fw, 1);
    }
    kfds[0] = fr;
    kfds[1] = fw;
    return 0;
}

int pipefs_set_nonblock(ax_inode *end, int on)
{
    if (!end || !end->priv || KIND(end) != K_END) return -AX_EINVAL;
    ((pend *)end->priv)->nonblock = on != 0;
    return 0;
}

static int64_t e_read(ax_inode *ino, uint64_t off, void *buf, size_t n)
{
    (void)off; /* pipes are not seekable; the offset is ignored */
    if (KIND(ino) != K_END) return -AX_EBADF; /* the FIFO node itself must be opened first */
    pend *e = ino->priv;
    pipe_t *p = e->p;
    if (!e->canread) return -AX_EBADF;
    if (n == 0) return 0;
    for (;;) {
        if (p->count) {
            size_t k = n < p->count ? n : p->count;
            ring_get(p, buf, k);
            ax_wake(&p->wchan);
            return (int64_t)k;
        }
        if (p->writers == 0) return 0; /* EOF */
        if (e->nonblock) return -AX_EAGAIN;
        int r = ax_wait_until(&p->rchan, read_ready, p);
        if (r < 0) return r;
    }
}

static int64_t e_write(ax_inode *ino, uint64_t off, const void *buf, size_t n)
{
    (void)off;
    if (KIND(ino) != K_END) return -AX_EBADF;
    pend *e = ino->priv;
    pipe_t *p = e->p;
    if (!e->canwrite) return -AX_EBADF;
    if (n == 0) return 0;
    const uint8_t *src = buf;
    int atomic = n <= PIPEFS_PIPE_BUF && n <= p->cap;
    size_t done = 0;
    for (;;) {
        if (p->readers == 0) return done ? (int64_t)done : -AX_EPIPE;
        size_t space = p->cap - p->count;
        size_t need = atomic ? n : 1;
        if (space >= need) {
            size_t k = n - done < space ? n - done : space;
            ring_put(p, src + done, k);
            done += k;
            ax_wake(&p->rchan);
            if (done == n) return (int64_t)n;
            continue;
        }
        if (e->nonblock) return done ? (int64_t)done : -AX_EAGAIN;
        wctx c = { p, need };
        int r = ax_wait_until(&p->wchan, write_ready, &c);
        if (r < 0) return done ? (int64_t)done : r;
    }
}

static int e_stat(ax_inode *ino, ax_vfs_stat_t *out)
{
    pipe_t *p;
    if (KIND(ino) == K_END) p = ((pend *)ino->priv)->p;
    else if (KIND(ino) == K_NODE) p = ((pnode *)ino->priv)->p;
    else p = NULL;
    out->ino = ino->ino;
    out->mode = ino->mode;
    out->nlink = ino->nlink;
    out->uid = ino->uid;
    out->gid = ino->gid;
    out->size = p ? p->count : 0; /* bytes currently buffered, like FIONREAD */
    out->blocks = 0;
    out->atime = ino->atime;
    out->mtime = ino->mtime;
    out->ctime = ino->ctime;
    out->rdev = 0;
    return 0;
}

/* ---- FIFO nodes (flat namespace under the pipefs root) ---- */

static pnode *find_node(pfs_t *fs, const char *name)
{
    for (pnode *n = fs->nodes; n; n = n->next) {
        size_t i = 0;
        while (n->name[i] && n->name[i] == name[i]) i++;
        if (n->name[i] == 0 && name[i] == 0) return n;
    }
    return NULL;
}

static void node_free(pnode *n)
{
    pipe_unref(n->p);
    ax_free(n);
}

static void node_detach(pfs_t *fs, pnode *n)
{
    for (pnode **pp = &fs->nodes; *pp; pp = &(*pp)->next) {
        if (*pp == n) {
            *pp = n->next;
            return;
        }
    }
}

static int wrap_node(ax_super *sb, pnode *n, ax_inode **out)
{
    if (n->vnode) {
        *out = ax_inode_get(n->vnode);
        return 0;
    }
    ax_inode *i = ax_inode_new(sb, n->ino, n->mode);
    if (!i) return -AX_ENOMEM;
    i->priv = n;
    i->nlink = n->nlink;
    n->vnode = i;
    *out = i;
    return 0;
}

static int p_mount(ax_blockdev *bdev, const char *opts, ax_super *sb, ax_inode **root)
{
    (void)bdev;
    size_t cap = PIPEFS_DEFAULT_CAPACITY;
    const char *p = opts;
    while (p && *p) {
        if (p[0] == 'c' && p[1] == 'a' && p[2] == 'p' && p[3] == 'a' && p[4] == 'c' &&
            p[5] == 'i' && p[6] == 't' && p[7] == 'y' && p[8] == '=') {
            const char *q = p + 9;
            size_t v = 0;
            if (*q < '0' || *q > '9') return -AX_EINVAL;
            while (*q >= '0' && *q <= '9') v = v * 10 + (size_t)(*q++ - '0');
            if (*q == 'k' || *q == 'K') { v <<= 10; q++; }
            else if (*q == 'm' || *q == 'M') { v <<= 20; q++; }
            if ((*q && *q != ',') || v == 0 || v > (1u << 26)) return -AX_EINVAL;
            cap = v;
            p = q;
        }
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
    pfs_t *fs = ax_alloc(sizeof *fs);
    if (!fs) return -AX_ENOMEM;
    fs->kind = K_ROOT;
    fs->next_ino = 2;
    fs->capacity = cap;
    ax_inode *r = ax_inode_new(sb, 1, AX_S_IFDIR | 0755);
    if (!r) {
        ax_free(fs);
        return -AX_ENOMEM;
    }
    r->priv = fs;
    r->nlink = 2;
    sb->priv = fs;
    sb->block_size = PIPEFS_PIPE_BUF;
    *root = r;
    return 0;
}

static void p_unmount(ax_super *sb)
{
    pfs_t *fs = sb->priv;
    while (fs->nodes) {
        pnode *n = fs->nodes;
        fs->nodes = n->next;
        node_free(n);
    }
    ax_free(fs);
    sb->priv = NULL;
}

static int p_lookup(ax_inode *dir, const char *name, ax_inode **out)
{
    if (KIND(dir) != K_ROOT) return -AX_ENOTDIR;
    pnode *n = find_node(dir->priv, name);
    if (!n) return -AX_ENOENT;
    return wrap_node(dir->sb, n, out);
}

static int p_readdir(ax_inode *dir, uint64_t *cookie, ax_dirent *out)
{
    if (KIND(dir) != K_ROOT) return -AX_ENOTDIR;
    pfs_t *fs = dir->priv;
    uint64_t c = *cookie;
    if (c < 2) {
        out->ino = 1;
        out->type = AX_DT_DIR;
        out->name[0] = '.';
        out->name[1] = c ? '.' : 0;
        out->name[2] = 0;
        *cookie = c + 1;
        return 1;
    }
    /* cookie = inode number of the last returned entry + 1 (inode numbers only grow) */
    pnode *best = NULL;
    for (pnode *n = fs->nodes; n; n = n->next)
        if (n->ino >= c && (!best || n->ino < best->ino)) best = n;
    if (!best) return 0;
    out->ino = best->ino;
    out->type = AX_DT_FIFO;
    mcopy(out->name, best->name, slen(best->name) + 1);
    *cookie = best->ino + 1;
    return 1;
}

static int p_create(ax_inode *dir, const char *name, uint32_t mode, ax_inode **out)
{
    if (KIND(dir) != K_ROOT) return -AX_ENOTDIR;
    pfs_t *fs = dir->priv;
    if ((mode & AX_S_IFMT) != AX_S_IFIFO) return -AX_EINVAL; /* pipefs only holds FIFOs */
    size_t len = slen(name);
    if (len == 0 || len > AX_NAME_MAX) return len ? -AX_ENAMETOOLONG : -AX_EINVAL;
    for (size_t i = 0; i < len; i++)
        if (name[i] == '/') return -AX_EINVAL;
    if ((len == 1 && name[0] == '.') || (len == 2 && name[0] == '.' && name[1] == '.'))
        return -AX_EINVAL;
    if (find_node(fs, name)) return -AX_EEXIST;
    pnode *n = ax_alloc(sizeof *n);
    if (!n) return -AX_ENOMEM;
    n->p = pipe_new(fs->capacity);
    if (!n->p) {
        ax_free(n);
        return -AX_ENOMEM;
    }
    n->p->refs = 1;
    n->kind = K_NODE;
    mcopy(n->name, name, len + 1);
    n->ino = fs->next_ino++;
    n->nlink = 1;
    n->mode = AX_S_IFIFO | (mode & 07777u);
    n->fs = fs;
    ax_inode *i;
    int rc = wrap_node(dir->sb, n, &i);
    if (rc) {
        node_free(n);
        return rc;
    }
    n->next = fs->nodes;
    fs->nodes = n;
    *out = i;
    return 0;
}

static int p_unlink(ax_inode *dir, const char *name)
{
    if (KIND(dir) != K_ROOT) return -AX_ENOTDIR;
    pfs_t *fs = dir->priv;
    pnode *n = find_node(fs, name);
    if (!n) return -AX_ENOENT;
    node_detach(fs, n);
    n->nlink = 0;
    if (n->vnode) n->vnode->nlink = 0;
    else node_free(n);
    return 0; /* an open vnode frees the node in release */
}

static void p_release(ax_inode *ino)
{
    switch (KIND(ino)) {
    case K_END:
        end_release(ino);
        break;
    case K_NODE: {
        pnode *n = ino->priv;
        n->vnode = NULL;
        if (n->nlink == 0) node_free(n); /* unlinked while referenced */
        break;
    }
    default:
        break; /* root: freed in unmount */
    }
}

int pipefs_open_fifo(ax_inode *fifo, uint32_t flags, ax_inode **end)
{
    if (!fifo || !fifo->priv || KIND(fifo) != K_NODE) return -AX_EINVAL;
    pnode *n = fifo->priv;
    pipe_t *p = n->p;
    uint32_t acc = flags & AX_VFS_O_ACCMODE;
    int nb = (flags & AX_O_NONBLOCK) != 0;
    if (acc == 3) return -AX_EINVAL;
    ax_inode *e1 = NULL;
    int rd = acc != AX_O_WRONLY, wr = acc != AX_O_RDONLY;

    if (acc == AX_O_WRONLY && nb && p->readers == 0) return -AX_ENXIO;
    uint64_t gen = (acc == AX_O_RDONLY) ? p->wgen : p->rgen;
    int rc = end_new(fifo->sb, p, rd, wr, nb, n->ino, &e1);
    if (rc) return rc;
    ax_wake(&p->ochan);
    /* POSIX blocking open: O_RDONLY waits until a writer has opened, O_WRONLY until a reader
     * has. "Has opened" includes one that already came and went (the generation moved), so
     * a reader cannot hang forever behind a writer that opened and closed. O_RDWR is both
     * sides at once and never waits. */
    if (!nb && acc != AX_O_RDWR) {
        octx c = { p, acc == AX_O_RDONLY, gen };
        while (!open_ready(&c)) {
            rc = ax_wait_until(&p->ochan, open_ready, &c);
            if (rc < 0) {
                ax_inode_put(e1); /* the release undoes the count */
                return rc;
            }
        }
    }
    *end = e1;
    return 0;
}

/* VFS open hook: a FIFO node yields a fresh end inode; ends and the root open as themselves. */
static int p_open(ax_inode *ino, uint32_t flags, ax_inode **replace)
{
    if (KIND(ino) != K_NODE) return 0;
    return pipefs_open_fifo(ino, flags, replace);
}

/* poll(2). Loads and compares only: it runs inside the scheduler's wait condition with IRQs off.
 * Reader end: POLLIN|POLLRDNORM while data is buffered; POLLHUP once no writer is left, but (for a
 * FIFO) only after some writer has been there, so a reader opened before any writer waits instead
 * of reporting HUP. Writer end: POLLOUT|POLLWRNORM while a PIPE_BUF write fits (POSIX: a ready
 * writer's write of PIPE_BUF bytes does not block); POLLERR when no reader is left (the next write
 * would be EPIPE). A reader is woken through rchan, a writer through wchan, so those are the
 * channels registered. IN/OUT are reported only if asked for; HUP and ERR always. */
static unsigned e_poll(ax_inode *ino, ax_file *file, unsigned events, struct ax_poll_table *pt)
{
    if (KIND(ino) != K_END) { /* the root directory (and anything else): ready for what the open mode allows */
        unsigned acc = file->flags & AX_VFS_O_ACCMODE, r = 0;
        if (acc != AX_O_WRONLY) r |= events & (AX_POLLIN | AX_POLLRDNORM);
        if (acc != AX_O_RDONLY) r |= events & (AX_POLLOUT | AX_POLLWRNORM);
        return r;
    }
    pend *e = ino->priv;
    pipe_t *p = e->p;
    unsigned r = 0;
    if (e->canread) {
        ax_poll_wait(pt, &p->rchan);
        if (p->count > 0 && (events & (AX_POLLIN | AX_POLLRDNORM))) r |= AX_POLLIN | AX_POLLRDNORM;
        if (p->writers == 0 && p->wgen != e->wgen0) r |= AX_POLLHUP;
    }
    if (e->canwrite) {
        ax_poll_wait(pt, &p->wchan);
        size_t need = p->cap < PIPEFS_PIPE_BUF ? p->cap : PIPEFS_PIPE_BUF;
        if (p->cap - p->count >= need && (events & (AX_POLLOUT | AX_POLLWRNORM))) r |= AX_POLLOUT | AX_POLLWRNORM;
        if (p->readers == 0) r |= AX_POLLERR;
    }
    return r;
}

/* fcntl(F_SETFL): the VFS passes the file's new flag word; only O_NONBLOCK matters here. */
static int p_setflags(ax_inode *ino, uint32_t flags)
{
    if (KIND(ino) != K_END) return 0;
    return pipefs_set_nonblock(ino, (flags & AX_O_NONBLOCK) != 0);
}

const ax_fs_ops pipefs_ops = {
    .mount = p_mount, .unmount = p_unmount,
    .lookup = p_lookup, .read = e_read, .write = e_write, .readdir = p_readdir,
    .create = p_create, .unlink = p_unlink, .stat = e_stat, .open = p_open, .setflags = p_setflags, .release = p_release, .poll = e_poll,
};

static ax_fs_type pipefs_type = {
    .name = "pipefs",
    .flags = AX_FS_NODEV,
    .ops = &pipefs_ops,
};

int pipefs_register(void)
{
    return ax_vfs_register_fs(&pipefs_type);
}
