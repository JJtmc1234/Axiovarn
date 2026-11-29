/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn tmpfs core. Original code, freestanding C. See tmpfs.h for the contract. */
#include "tmpfs.h"

typedef struct tmpfs_ent tmpfs_ent;

struct tmpfs_ent {
    tmpfs_ent *next;
    uint64_t seq;       /* monotonically increasing per directory; used as readdir cookie */
    tmpfs_node *node;
    size_t namelen;
    char name[];        /* NUL terminated */
};

struct tmpfs_node {
    tmpfs_fs *fs;
    tmpfs_node *fs_prev, *fs_next;   /* list of all nodes, for teardown and counting */
    uint64_t ino;
    uint32_t type;                   /* TMPFS_S_IFDIR / REG / LNK */
    uint32_t perm;
    uint32_t uid, gid;
    uint32_t nlink;                  /* directory entries naming this node (dirs: 2 + subdirs) */
    uint32_t refs;                   /* outside holders */
    uint64_t size;
    uint64_t atime, mtime, ctime;
    uint64_t rdev;                   /* CHR/BLK only */
    /* regular file: sparse page table (NULL page reads as zeros) */
    uint8_t **pages;
    size_t pages_cap;
    uint64_t pages_used;
    /* symlink: target is stored in sym (size bytes, NUL terminated) */
    char *sym;
    /* directory */
    tmpfs_ent *head, *tail;
    uint64_t next_seq;
    tmpfs_node *parent;              /* NULL once removed; root's parent is itself */
    void *vnode;                     /* VFS adapter's inode for this node, if any */
};

struct tmpfs_fs {
    tmpfs_node *root;
    tmpfs_node *nodes;
    uint64_t node_count;
    uint64_t next_ino;
    uint64_t used_pages;
    uint64_t max_pages;              /* 0 = unlimited */
    uint64_t max_inodes;             /* 0 = unlimited; counts every live node including the root and unlinked-but-open ones */
};

/* ---- small helpers (no libc) ---- */

static void tm_memcpy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--) *dp++ = *sp++;
}

static void tm_memset(void *d, int c, size_t n)
{
    uint8_t *dp = d;
    while (n--) *dp++ = (uint8_t)c;
}

static size_t tm_strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int tm_streq(const char *a, size_t an, const char *b)
{
    for (size_t i = 0; i < an; i++)
        if (b[i] != a[i]) return 0;
    return b[an] == 0;
}

static void *zalloc(size_t n)
{
    void *p = ax_alloc(n);
    if (p) tm_memset(p, 0, n);
    return p;
}

static void touch_c(tmpfs_node *n) { n->ctime = ax_time_now(); }

static void touch_mc(tmpfs_node *n) { n->mtime = n->ctime = ax_time_now(); }

static int check_name(const char *name, size_t *lenp)
{
    size_t n = 0;
    if (!name) return -TMPFS_EINVAL;
    while (name[n]) {
        if (name[n] == '/') return -TMPFS_EINVAL;
        if (++n > TMPFS_NAME_MAX) return -TMPFS_ENAMETOOLONG;
    }
    if (n == 0) return -TMPFS_EINVAL;
    if ((n == 1 && name[0] == '.') || (n == 2 && name[0] == '.' && name[1] == '.'))
        return -TMPFS_EINVAL;
    *lenp = n;
    return 0;
}

/* ---- node lifetime ---- */

static tmpfs_node *node_new(tmpfs_fs *fs, uint32_t type, uint32_t perm)
{
    tmpfs_node *n = zalloc(sizeof *n);
    if (!n) return NULL;
    n->fs = fs;
    n->type = type;
    n->perm = perm & 07777u;
    n->refs = 1;
    n->ino = fs->next_ino++;
    n->next_seq = 2;
    n->atime = n->mtime = n->ctime = ax_time_now();
    n->fs_next = fs->nodes;
    if (fs->nodes) fs->nodes->fs_prev = n;
    fs->nodes = n;
    fs->node_count++;
    return n;
}

static void node_release_storage(tmpfs_node *n)
{
    tmpfs_fs *fs = n->fs;
    for (size_t i = 0; i < n->pages_cap; i++) {
        if (n->pages[i]) {
            ax_free(n->pages[i]);
            fs->used_pages--;
        }
    }
    if (n->pages) ax_free(n->pages);
    if (n->sym) ax_free(n->sym);
    for (tmpfs_ent *e = n->head; e;) {
        tmpfs_ent *nx = e->next;
        ax_free(e);
        e = nx;
    }
}

static void node_free(tmpfs_node *n)
{
    tmpfs_fs *fs = n->fs;
    node_release_storage(n);
    if (n->fs_prev) n->fs_prev->fs_next = n->fs_next; else fs->nodes = n->fs_next;
    if (n->fs_next) n->fs_next->fs_prev = n->fs_prev;
    fs->node_count--;
    ax_free(n);
}

static void node_maybe_free(tmpfs_node *n)
{
    if (n->nlink == 0 && n->refs == 0 && n != n->fs->root) node_free(n);
}

void tmpfs_hold(tmpfs_node *n) { n->refs++; }

void tmpfs_release(tmpfs_node *n)
{
    if (n->refs) n->refs--;
    node_maybe_free(n);
}

int tmpfs_create_fs(uint64_t max_bytes, tmpfs_fs **out)
{
    return tmpfs_create_fs_ex(max_bytes, 0, out);
}

int tmpfs_create_fs_ex(uint64_t max_bytes, uint64_t max_inodes, tmpfs_fs **out)
{
    tmpfs_fs *fs = zalloc(sizeof *fs);
    if (!fs) return -TMPFS_ENOMEM;
    fs->next_ino = 1;
    fs->max_pages = (max_bytes + TMPFS_PAGE_SIZE - 1) / TMPFS_PAGE_SIZE;
    fs->max_inodes = max_inodes;
    fs->root = node_new(fs, TMPFS_S_IFDIR, 0755);
    if (!fs->root) {
        ax_free(fs);
        return -TMPFS_ENOMEM;
    }
    fs->root->nlink = 2;
    fs->root->parent = fs->root;
    *out = fs;
    return 0;
}

void tmpfs_destroy_fs(tmpfs_fs *fs)
{
    if (!fs) return;
    while (fs->nodes) {
        tmpfs_node *n = fs->nodes;
        fs->nodes = n->fs_next;
        node_release_storage(n);
        ax_free(n);
    }
    ax_free(fs);
}

tmpfs_node *tmpfs_root(tmpfs_fs *fs) { return fs->root; }

/* ---- directory entries ---- */

static tmpfs_ent *ent_find(tmpfs_node *dir, const char *name, size_t len)
{
    for (tmpfs_ent *e = dir->head; e; e = e->next)
        if (e->namelen == len && tm_streq(name, len, e->name)) return e;
    return NULL;
}

static tmpfs_ent *ent_alloc(const char *name, size_t len, tmpfs_node *node)
{
    tmpfs_ent *e = ax_alloc(sizeof *e + len + 1);
    if (!e) return NULL;
    e->next = NULL;
    e->seq = 0;
    e->node = node;
    e->namelen = len;
    tm_memcpy(e->name, name, len);
    e->name[len] = 0;
    return e;
}

static void ent_append(tmpfs_node *dir, tmpfs_ent *e)
{
    e->seq = dir->next_seq++;
    e->next = NULL;
    if (dir->tail) dir->tail->next = e; else dir->head = e;
    dir->tail = e;
}

static void ent_unlink(tmpfs_node *dir, tmpfs_ent *e)
{
    tmpfs_ent *prev = NULL;
    for (tmpfs_ent *c = dir->head; c; prev = c, c = c->next) {
        if (c == e) {
            if (prev) prev->next = c->next; else dir->head = c->next;
            if (dir->tail == c) dir->tail = prev;
            return;
        }
    }
}

static int dir_check(tmpfs_node *dir)
{
    if (dir->type != TMPFS_S_IFDIR) return -TMPFS_ENOTDIR;
    if (dir->nlink == 0) return -TMPFS_ENOENT; /* removed directory */
    return 0;
}

/* Shared front half of create/mkdir/symlink. */
static int prepare_new(tmpfs_node *dir, const char *name, size_t *len)
{
    int r = dir_check(dir);
    if (r) return r;
    r = check_name(name, len);
    if (r) return r;
    if (ent_find(dir, name, *len)) return -TMPFS_EEXIST;
    return 0;
}

/* Creators only (link and rename need no new node): the nr_inodes= limit. */
static int inode_room(tmpfs_fs *fs)
{
    return fs->max_inodes && fs->node_count >= fs->max_inodes ? -TMPFS_ENOSPC : 0;
}

/* Back half: attach a fresh node (refs == 1, nlink == 0) under dir. Frees node on failure. */
static int attach_new(tmpfs_node *dir, const char *name, size_t len, tmpfs_node *n, tmpfs_node **out)
{
    tmpfs_ent *e = ent_alloc(name, len, n);
    if (!e) {
        n->refs = 0;
        node_free(n);
        return -TMPFS_ENOMEM;
    }
    ent_append(dir, e);
    touch_mc(dir);
    if (n->type != TMPFS_S_IFDIR) {
        n->nlink = 1;
    } else {
        n->nlink = 2;
        n->parent = dir;
        dir->nlink++;
    }
    if (out) *out = n; else tmpfs_release(n);
    return 0;
}

int tmpfs_lookup(tmpfs_node *dir, const char *name, tmpfs_node **out)
{
    if (dir->type != TMPFS_S_IFDIR) return -TMPFS_ENOTDIR;
    if (!name || !*name) return -TMPFS_ENOENT;
    size_t len = tm_strlen(name);
    tmpfs_node *r = NULL;
    if (len == 1 && name[0] == '.') {
        r = dir;
    } else if (len == 2 && name[0] == '.' && name[1] == '.') {
        r = dir->parent ? dir->parent : dir;
    } else {
        tmpfs_ent *e = ent_find(dir, name, len);
        if (!e) return -TMPFS_ENOENT;
        r = e->node;
    }
    r->refs++;
    *out = r;
    return 0;
}

int tmpfs_create(tmpfs_node *dir, const char *name, uint32_t perm, tmpfs_node **out)
{
    size_t len;
    int r = prepare_new(dir, name, &len);
    if (r) return r;
    if ((r = inode_room(dir->fs)) != 0) return r;
    tmpfs_node *n = node_new(dir->fs, TMPFS_S_IFREG, perm);
    if (!n) return -TMPFS_ENOMEM;
    return attach_new(dir, name, len, n, out);
}

int tmpfs_mkdir(tmpfs_node *dir, const char *name, uint32_t perm, tmpfs_node **out)
{
    size_t len;
    int r = prepare_new(dir, name, &len);
    if (r) return r;
    if ((r = inode_room(dir->fs)) != 0) return r;
    if (dir->nlink >= TMPFS_LINK_MAX) return -TMPFS_EMLINK;
    tmpfs_node *n = node_new(dir->fs, TMPFS_S_IFDIR, perm);
    if (!n) return -TMPFS_ENOMEM;
    return attach_new(dir, name, len, n, out);
}

int tmpfs_mknod(tmpfs_node *dir, const char *name, uint32_t mode, uint64_t rdev, tmpfs_node **out)
{
    uint32_t type = mode & TMPFS_S_IFMT;
    if (type == TMPFS_S_IFREG) return tmpfs_create(dir, name, mode & 07777u, out);
    if (type != TMPFS_S_IFCHR && type != TMPFS_S_IFBLK && type != TMPFS_S_IFIFO &&
        type != TMPFS_S_IFSOCK)
        return -TMPFS_EINVAL;
    size_t len;
    int r = prepare_new(dir, name, &len);
    if (r) return r;
    if ((r = inode_room(dir->fs)) != 0) return r;
    tmpfs_node *n = node_new(dir->fs, type, mode & 07777u);
    if (!n) return -TMPFS_ENOMEM;
    n->rdev = (type == TMPFS_S_IFCHR || type == TMPFS_S_IFBLK) ? rdev : 0;
    return attach_new(dir, name, len, n, out);
}

int tmpfs_symlink(tmpfs_node *dir, const char *name, const char *target, tmpfs_node **out)
{
    size_t len;
    int r = prepare_new(dir, name, &len);
    if (r) return r;
    if ((r = inode_room(dir->fs)) != 0) return r;
    if (!target || !*target) return -TMPFS_ENOENT;
    size_t tl = tm_strlen(target);
    if (tl > TMPFS_SYMLINK_MAX) return -TMPFS_ENAMETOOLONG;
    tmpfs_node *n = node_new(dir->fs, TMPFS_S_IFLNK, 0777);
    if (!n) return -TMPFS_ENOMEM;
    n->sym = ax_alloc(tl + 1);
    if (!n->sym) {
        n->refs = 0;
        node_free(n);
        return -TMPFS_ENOMEM;
    }
    tm_memcpy(n->sym, target, tl + 1);
    n->size = tl;
    return attach_new(dir, name, len, n, out);
}

int tmpfs_link(tmpfs_node *dir, const char *name, tmpfs_node *target)
{
    size_t len;
    int r = prepare_new(dir, name, &len);
    if (r) return r;
    if (target->fs != dir->fs) return -TMPFS_EXDEV;
    if (target->type == TMPFS_S_IFDIR) return -TMPFS_EPERM;
    if (target->nlink == 0) return -TMPFS_ENOENT;
    if (target->nlink >= TMPFS_LINK_MAX) return -TMPFS_EMLINK;
    tmpfs_ent *e = ent_alloc(name, len, target);
    if (!e) return -TMPFS_ENOMEM;
    ent_append(dir, e);
    target->nlink++;
    touch_c(target);
    touch_mc(dir);
    return 0;
}

int tmpfs_unlink(tmpfs_node *dir, const char *name)
{
    size_t len;
    int r = dir_check(dir);
    if (r) return r;
    r = check_name(name, &len);
    if (r) return r;
    tmpfs_ent *e = ent_find(dir, name, len);
    if (!e) return -TMPFS_ENOENT;
    tmpfs_node *n = e->node;
    if (n->type == TMPFS_S_IFDIR) return -TMPFS_EISDIR;
    ent_unlink(dir, e);
    ax_free(e);
    n->nlink--;
    touch_c(n);
    touch_mc(dir);
    node_maybe_free(n);
    return 0;
}

int tmpfs_rmdir(tmpfs_node *dir, const char *name)
{
    size_t len;
    int r = dir_check(dir);
    if (r) return r;
    r = check_name(name, &len);
    if (r) return r;
    tmpfs_ent *e = ent_find(dir, name, len);
    if (!e) return -TMPFS_ENOENT;
    tmpfs_node *n = e->node;
    if (n->type != TMPFS_S_IFDIR) return -TMPFS_ENOTDIR;
    if (n->head) return -TMPFS_ENOTEMPTY;
    ent_unlink(dir, e);
    ax_free(e);
    n->nlink = 0;
    n->parent = NULL;
    dir->nlink--;
    touch_mc(dir);
    node_maybe_free(n);
    return 0;
}

int tmpfs_rename(tmpfs_node *od, const char *on, tmpfs_node *nd, const char *nn)
{
    size_t olen, nlen;
    int r = dir_check(od);
    if (r) return r;
    r = dir_check(nd);
    if (r) return r;
    if (od->fs != nd->fs) return -TMPFS_EXDEV;
    if ((r = check_name(on, &olen)) != 0) return r;
    if ((r = check_name(nn, &nlen)) != 0) return r;

    tmpfs_ent *se = ent_find(od, on, olen);
    if (!se) return -TMPFS_ENOENT;
    tmpfs_node *src = se->node;
    tmpfs_ent *de = ent_find(nd, nn, nlen);
    tmpfs_node *victim = de ? de->node : NULL;

    if (victim == src) return 0; /* same node (also covers rename to itself): POSIX no-op */

    if (src->type == TMPFS_S_IFDIR) {
        if (victim) {
            if (victim->type != TMPFS_S_IFDIR) return -TMPFS_ENOTDIR;
            if (victim->head) return -TMPFS_ENOTEMPTY;
        }
        /* refuse to move a directory into its own subtree */
        for (tmpfs_node *p = nd; p; p = (p == p->fs->root) ? NULL : p->parent)
            if (p == src) return -TMPFS_EINVAL;
        if (od != nd && !victim && nd->nlink >= TMPFS_LINK_MAX) return -TMPFS_EMLINK;
    } else if (victim && victim->type == TMPFS_S_IFDIR) {
        return -TMPFS_EISDIR;
    }

    /* Allocate before mutating so nothing below can fail. */
    tmpfs_ent *ne = ent_alloc(nn, nlen, src);
    if (!ne) return -TMPFS_ENOMEM;

    if (victim) {
        ent_unlink(nd, de);
        ax_free(de);
        if (victim->type == TMPFS_S_IFDIR) {
            victim->nlink = 0;
            victim->parent = NULL;
            nd->nlink--;
        } else {
            victim->nlink--;
        }
    }
    ent_unlink(od, se);
    ax_free(se);
    ent_append(nd, ne);
    if (src->type == TMPFS_S_IFDIR && od != nd) {
        od->nlink--;
        nd->nlink++;
        src->parent = nd;
    }
    touch_c(src);
    touch_mc(od);
    touch_mc(nd);
    if (victim) {
        touch_c(victim);
        node_maybe_free(victim);
    }
    return 0;
}

/* ---- file data ---- */

#define MAX_FILE_SIZE (1ULL << 40)

static int pages_reserve(tmpfs_node *n, size_t need)
{
    if (need <= n->pages_cap) return 0;
    size_t cap = n->pages_cap ? n->pages_cap : 8;
    while (cap < need) cap *= 2;
    uint8_t **np = zalloc(cap * sizeof *np);
    if (!np) return -TMPFS_ENOMEM;
    for (size_t i = 0; i < n->pages_cap; i++) np[i] = n->pages[i];
    if (n->pages) ax_free(n->pages);
    n->pages = np;
    n->pages_cap = cap;
    return 0;
}

static int data_check(tmpfs_node *n)
{
    if (n->type == TMPFS_S_IFDIR) return -TMPFS_EISDIR;
    if (n->type != TMPFS_S_IFREG) return -TMPFS_EINVAL;
    return 0;
}

int64_t tmpfs_read(tmpfs_node *n, uint64_t off, void *buf, size_t len)
{
    int r = data_check(n);
    if (r) return r;
    if (off >= n->size || len == 0) return 0;
    uint64_t avail = n->size - off;
    size_t todo = len < avail ? len : (size_t)avail;
    uint8_t *out = buf;
    size_t done = 0;
    while (done < todo) {
        uint64_t pos = off + done;
        size_t pi = (size_t)(pos / TMPFS_PAGE_SIZE);
        size_t po = (size_t)(pos % TMPFS_PAGE_SIZE);
        size_t chunk = TMPFS_PAGE_SIZE - po;
        if (chunk > todo - done) chunk = todo - done;
        if (pi < n->pages_cap && n->pages[pi]) tm_memcpy(out + done, n->pages[pi] + po, chunk);
        else tm_memset(out + done, 0, chunk);
        done += chunk;
    }
    n->atime = ax_time_now();
    return (int64_t)done;
}

int64_t tmpfs_write(tmpfs_node *n, uint64_t off, const void *buf, size_t len)
{
    int r = data_check(n);
    if (r) return r;
    if (len == 0) return 0;
    if (off > MAX_FILE_SIZE || len > MAX_FILE_SIZE - off) return -TMPFS_EFBIG;
    tmpfs_fs *fs = n->fs;
    const uint8_t *in = buf;
    size_t done = 0;
    int err = 0;
    while (done < len) {
        uint64_t pos = off + done;
        size_t pi = (size_t)(pos / TMPFS_PAGE_SIZE);
        size_t po = (size_t)(pos % TMPFS_PAGE_SIZE);
        size_t chunk = TMPFS_PAGE_SIZE - po;
        if (chunk > len - done) chunk = len - done;
        if ((err = pages_reserve(n, pi + 1)) != 0) break;
        if (!n->pages[pi]) {
            if (fs->max_pages && fs->used_pages >= fs->max_pages) {
                err = -TMPFS_ENOSPC;
                break;
            }
            uint8_t *pg = zalloc(TMPFS_PAGE_SIZE);
            if (!pg) {
                err = -TMPFS_ENOMEM;
                break;
            }
            n->pages[pi] = pg;
            n->pages_used++;
            fs->used_pages++;
        }
        tm_memcpy(n->pages[pi] + po, in + done, chunk);
        done += chunk;
        if (off + done > n->size) n->size = off + done;
    }
    if (done == 0 && err) return err;
    touch_mc(n);
    return (int64_t)done;
}

int tmpfs_truncate(tmpfs_node *n, uint64_t size)
{
    int r = data_check(n);
    if (r) return r;
    if (size > MAX_FILE_SIZE) return -TMPFS_EFBIG;
    if (size < n->size) {
        size_t keep = (size_t)((size + TMPFS_PAGE_SIZE - 1) / TMPFS_PAGE_SIZE);
        for (size_t i = keep; i < n->pages_cap; i++) {
            if (n->pages[i]) {
                ax_free(n->pages[i]);
                n->pages[i] = NULL;
                n->pages_used--;
                n->fs->used_pages--;
            }
        }
        size_t tail = (size_t)(size % TMPFS_PAGE_SIZE);
        size_t pi = (size_t)(size / TMPFS_PAGE_SIZE);
        if (tail && pi < n->pages_cap && n->pages[pi])
            tm_memset(n->pages[pi] + tail, 0, TMPFS_PAGE_SIZE - tail);
    }
    n->size = size;
    touch_mc(n);
    return 0;
}

/* Preallocate the pages covering [off, off+len) with zero pages. All or nothing: new pages are
 * staged on a list threaded through their own first 16 bytes and installed only when every one was
 * obtained, so a failure (ENOSPC against the size= limit, ENOMEM) leaves the file untouched.
 * Without KEEP_SIZE the file size grows to off+len. */
int tmpfs_fallocate(tmpfs_node *n, int keep_size, uint64_t off, uint64_t len)
{
    int r = data_check(n);
    if (r) return r;
    if (len == 0) return -TMPFS_EINVAL;
    if (off > MAX_FILE_SIZE || len > MAX_FILE_SIZE - off) return -TMPFS_EFBIG;
    tmpfs_fs *fs = n->fs;
    size_t first = (size_t)(off / TMPFS_PAGE_SIZE), last = (size_t)((off + len - 1) / TMPFS_PAGE_SIZE);
    if ((r = pages_reserve(n, last + 1)) != 0) return r;
    uint8_t *staged = NULL;
    uint64_t nstaged = 0;
    for (size_t i = first; i <= last && !r; i++) {
        if (n->pages[i]) continue;
        if (fs->max_pages && fs->used_pages + nstaged >= fs->max_pages) {
            r = -TMPFS_ENOSPC;
            break;
        }
        uint8_t *pg = zalloc(TMPFS_PAGE_SIZE);
        if (!pg) {
            r = -TMPFS_ENOMEM;
            break;
        }
        uint64_t idx = i;
        tm_memcpy(pg, &idx, sizeof idx);
        tm_memcpy(pg + sizeof idx, &staged, sizeof staged);
        staged = pg;
        nstaged++;
    }
    while (staged) { /* install on success, free on failure; either way unthread the list */
        uint8_t *pg = staged;
        uint64_t idx;
        tm_memcpy(&idx, pg, sizeof idx);
        tm_memcpy(&staged, pg + sizeof idx, sizeof staged);
        if (r) {
            ax_free(pg);
        } else {
            tm_memset(pg, 0, sizeof idx + sizeof staged);
            n->pages[idx] = pg;
        }
    }
    if (r) return r;
    n->pages_used += nstaged;
    fs->used_pages += nstaged;
    if (!keep_size && off + len > n->size) n->size = off + len;
    touch_mc(n);
    return 0;
}

uint64_t tmpfs_max_pages(tmpfs_fs *fs) { return fs->max_pages; }
uint64_t tmpfs_max_inodes(tmpfs_fs *fs) { return fs->max_inodes; }

/* Change the limits of a live filesystem (remount). Nothing changes unless both succeed. A limit may not be
 * set below what is already in use: -EINVAL (Linux: "Cannot retroactively limit size"). 0 = unlimited. */
int tmpfs_set_limits(tmpfs_fs *fs, int set_size, uint64_t max_bytes, int set_inodes, uint64_t max_inodes)
{
    uint64_t pages = (max_bytes + TMPFS_PAGE_SIZE - 1) / TMPFS_PAGE_SIZE;
    if (set_size && max_bytes && pages < fs->used_pages) return -TMPFS_EINVAL;
    if (set_inodes && max_inodes && max_inodes < fs->node_count) return -TMPFS_EINVAL;
    if (set_size) fs->max_pages = max_bytes ? pages : 0;
    if (set_inodes) fs->max_inodes = max_inodes;
    return 0;
}

/* ---- metadata ---- */

int tmpfs_readdir(tmpfs_node *dir, uint64_t *cookie, tmpfs_dirent *out)
{
    if (dir->type != TMPFS_S_IFDIR) return -TMPFS_ENOTDIR;
    uint64_t c = *cookie;
    if (c == 0 || c == 1) {
        tmpfs_node *t = (c == 0) ? dir : (dir->parent ? dir->parent : dir);
        out->ino = t->ino;
        out->type = TMPFS_S_IFDIR;
        out->name[0] = '.';
        out->name[1] = (c == 1) ? '.' : 0;
        out->name[2] = 0;
        *cookie = c + 1;
        return 1;
    }
    for (tmpfs_ent *e = dir->head; e; e = e->next) {
        if (e->seq >= c) {
            out->ino = e->node->ino;
            out->type = e->node->type;
            tm_memcpy(out->name, e->name, e->namelen + 1);
            *cookie = e->seq + 1;
            return 1;
        }
    }
    return 0;
}

int tmpfs_readlink(tmpfs_node *n, char *buf, size_t len)
{
    if (n->type != TMPFS_S_IFLNK) return -TMPFS_EINVAL;
    size_t k = n->size < len ? (size_t)n->size : len;
    tm_memcpy(buf, n->sym, k);
    return (int)k;
}

int tmpfs_stat(tmpfs_node *n, tmpfs_statbuf *st)
{
    st->ino = n->ino;
    st->mode = n->type | n->perm;
    st->nlink = n->nlink;
    st->uid = n->uid;
    st->gid = n->gid;
    st->size = n->size;
    st->blocks = n->pages_used;
    st->atime = n->atime;
    st->mtime = n->mtime;
    st->ctime = n->ctime;
    st->rdev = n->rdev;
    return 0;
}

int tmpfs_chmod(tmpfs_node *n, uint32_t perm)
{
    n->perm = perm & 07777u;
    touch_c(n);
    return 0;
}

int tmpfs_chown(tmpfs_node *n, uint32_t uid, uint32_t gid)
{
    n->uid = uid;
    n->gid = gid;
    touch_c(n);
    return 0;
}

int tmpfs_utimes(tmpfs_node *n, unsigned flags, uint64_t atime, uint64_t mtime)
{
    if (flags & 1u) n->atime = atime;
    if (flags & 2u) n->mtime = mtime;
    touch_c(n);
    return 0;
}

void *tmpfs_node_vnode(tmpfs_node *n) { return n->vnode; }
void tmpfs_node_set_vnode(tmpfs_node *n, void *vnode) { n->vnode = vnode; }

uint64_t tmpfs_node_count(tmpfs_fs *fs) { return fs->node_count; }
uint64_t tmpfs_used_pages(tmpfs_fs *fs) { return fs->used_pages; }
