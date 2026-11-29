/* SPDX-License-Identifier: MIT */
/* pipefs host tests against W01's real VFS core. Unit tests on Mother's userspace, not kernel tests. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pipefs.h"
#include "host_alloc.h"

static int checks, failures, log_warns;
void ax_log(int l, const char *f, ...) { (void)f; if (l <= AX_LOG_WARN) log_warns++; }
void ax_panic(const char *f, ...)
{
    va_list a; va_start(a, f); fprintf(stderr, "PANIC: "); vfprintf(stderr, f, a); va_end(a);
    fputc('\n', stderr); exit(1);
}
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("  FAIL line %d: %s == %lld, want %lld\n", __LINE__, #a, _a, _b); } } while (0)

/* Scheduler stand-in: ax_wait_until runs a test-provided action that plays "the other thread". */
static int (*wait_hook)(void *chan);
static int waits;
int ax_wait_until(void *chan, int (*cond)(void *), void *arg)
{
    if (cond(arg)) return 0; /* the real hook checks atomically; callers loop on the result */
    waits++;
    if (!wait_hook || waits > 100) return -AX_EINTR; /* never hang the test */
    return wait_hook(chan);
}
static int wakes;
static void *last_woken;
void ax_wake(void *chan) { last_woken = chan; wakes++; }

static ax_mount *mnt;
static ax_super *sb;

static void setup(const char *opts)
{
    static int registered;
    if (!registered) { EQ(pipefs_register(), 0); registered = 1; }
    EQ(ax_vfs_mount("pipefs", NULL, opts, NULL, &mnt), 0);
    sb = mnt->sb;
    wait_hook = NULL;
    waits = 0;
}

static void teardown(void)
{
    log_warns = 0;
    EQ(ax_vfs_umount(mnt), 0);
    EQ(log_warns, 0);
    EQ(host_outstanding, 0);
    host_outstanding = 0;
}

static int64_t rd(ax_inode *i, void *b, size_t n) { return ax_vfs_read(i, 0, b, n); }
static int64_t wr(ax_inode *i, const void *b, size_t n) { return ax_vfs_write(i, 0, b, n); }

static void t_basic(void)
{
    setup("capacity=16");
    ax_inode *r, *w;
    EQ(pipefs_pipe(sb, AX_O_NONBLOCK, &r, &w), 0);
    char b[32];
    EQ(wr(w, "abcdef", 6), 6);
    ax_vfs_stat_t st;
    EQ(ax_vfs_stat(r, &st), 0);
    EQ(st.size, 6);
    EQ((st.mode & AX_S_IFMT) == AX_S_IFIFO, 1);
    EQ(rd(r, b, 4), 4);
    EQ(memcmp(b, "abcd", 4), 0);
    EQ(rd(r, b, 32), 2);
    EQ(memcmp(b, "ef", 2), 0);
    EQ(rd(r, b, 32), -AX_EAGAIN); /* empty, writer still open */
    EQ(rd(w, b, 1), -AX_EBADF);
    EQ(wr(r, "x", 1), -AX_EBADF);
    EQ(rd(r, b, 0), 0);
    EQ(wr(w, "", 0), 0);

    /* random traffic through a 16 byte ring: byte order must hold across wraparound */
    unsigned long long seed = 12345;
#define RND() (seed = seed * 6364136223846793005ULL + 1442695040888963407ULL, (unsigned)(seed >> 33))
    unsigned wc = 0, rc = 0;
    int bad = 0;
    for (int it = 0; it < 5000; it++) {
        unsigned k = 1 + RND() % 8;
        if (RND() & 1) {
            unsigned char chunk[8];
            for (unsigned j = 0; j < k; j++) chunk[j] = (unsigned char)(wc + j);
            int64_t n = wr(w, chunk, k);
            if (k <= 16 - (wc - rc)) {
                if (n != (int64_t)k) bad++;
                else wc += k;
            } else if (n != -AX_EAGAIN) {
                bad++;
            }
        } else {
            unsigned char got[8];
            int64_t n = rd(r, got, k);
            unsigned avail = wc - rc;
            if (avail == 0) {
                if (n != -AX_EAGAIN) bad++;
            } else {
                unsigned want = k < avail ? k : avail;
                if (n != (int64_t)want) { bad++; continue; }
                for (unsigned j = 0; j < want; j++)
                    if (got[j] != (unsigned char)(rc + j)) bad++;
                rc += want;
            }
        }
    }
    EQ(bad, 0);
    ax_inode_put(r);
    ax_inode_put(w);
    teardown();
}

static void t_eof_epipe(void)
{
    setup("capacity=64");
    ax_inode *r, *w;
    char b[16];
    EQ(pipefs_pipe(sb, 0, &r, &w), 0);
    EQ(wr(w, "tail", 4), 4);
    ax_inode_put(w); /* last writer gone: buffered data first, then EOF */
    EQ(rd(r, b, 16), 4);
    EQ(memcmp(b, "tail", 4), 0);
    EQ(rd(r, b, 16), 0);
    EQ(rd(r, b, 16), 0); /* EOF is sticky */
    ax_inode_put(r);

    EQ(pipefs_pipe(sb, 0, &r, &w), 0);
    ax_inode_put(r); /* no readers */
    EQ(wr(w, "x", 1), -AX_EPIPE);
    ax_inode_put(w);
    teardown();
}

static void t_dup_semantics(void)
{
    setup("capacity=64");
    ax_inode *r, *w;
    EQ(pipefs_pipe(sb, 0, &r, &w), 0);
    ax_dentry *dr = ax_dentry_new(NULL, "r", r), *dw = ax_dentry_new(NULL, "w", w);
    ax_fdtable *t = ax_fdtable_new();
    int fr = ax_fd_open(t, dr, AX_O_RDONLY), fw = ax_fd_open(t, dw, AX_O_WRONLY);
    EQ(fr >= 0 && fw >= 0, 1);
    ax_dentry_put(dr); /* the fd table holds its own references; keeping ours would pin the ends */
    ax_dentry_put(dw);
    int fw2 = ax_fd_dup(t, fw);
    EQ(fw2 >= 0, 1);
    EQ(ax_fd_write(t, fw, "hi", 2), 2);
    EQ(ax_fd_close(t, fw), 0);
    /* a dup of the write end is still open: no EOF yet, so reads would block */
    char b[8];
    EQ(ax_fd_read(t, fr, b, 8), 2);
    wait_hook = NULL;
    EQ(ax_fd_read(t, fr, b, 8), -AX_EINTR); /* would block; the stub scheduler interrupts */
    EQ(ax_fd_close(t, fw2), 0);
    EQ(ax_fd_read(t, fr, b, 8), 0); /* now EOF */
    /* cloned table (fork): closing in the parent does not close the child's end */
    ax_fdtable *child = ax_fdtable_clone(t);
    EQ(ax_fd_close(t, fr), 0);
    EQ(ax_fd_read(child, fr, b, 8), 0);
    ax_fdtable_free(child);
    ax_fdtable_free(t);
    teardown();
}

static void t_nonblock(void)
{
    setup("capacity=16");
    ax_inode *r, *w;
    EQ(pipefs_pipe(sb, 0, &r, &w), 0);
    char b[64];
    EQ(pipefs_set_nonblock(r, 1), 0);
    EQ(pipefs_set_nonblock(w, 1), 0);
    EQ(rd(r, b, 8), -AX_EAGAIN);
    EQ(wr(w, "0123456789", 10), 10);
    EQ(wr(w, "0123456789", 10), -AX_EAGAIN); /* atomic write that does not fit: nothing written */
    ax_vfs_stat_t st;
    ax_vfs_stat(r, &st);
    EQ(st.size, 10);
    /* a write larger than the ring is not atomic and may be partial */
    EQ(rd(r, b, 64), 10);
    EQ(wr(w, "ABCDEFGHIJKLMNOPQRST", 20), 16);
    EQ(wr(w, "x", 1), -AX_EAGAIN);
    EQ(rd(r, b, 64), 16);
    EQ(memcmp(b, "ABCDEFGHIJKLMNOP", 16), 0);
    EQ(pipefs_set_nonblock(NULL, 1), -AX_EINVAL);
    ax_inode_put(r);
    ax_inode_put(w);
    teardown();
}

/* ---- blocking, driven by the scheduler stand-in ---- */
static ax_inode *h_r, *h_w;
static char h_in[256];
static char h_got[256];
static size_t h_got_len;
static int h_mode;

static int hook(void *chan)
{
    (void)chan;
    switch (h_mode) {
    case 1: /* reader blocked: another thread writes two bytes */
        wr(h_w, "hi", 2);
        return 0;
    case 2: /* reader blocked: another thread closes the write end */
        ax_inode_put(h_w);
        h_w = NULL;
        return 0;
    case 3: { /* writer blocked on a full pipe: another thread drains it */
        char b[64];
        int64_t n = rd(h_r, b, sizeof b);
        if (n > 0) { memcpy(h_got + h_got_len, b, (size_t)n); h_got_len += (size_t)n; }
        return 0;
    }
    case 4: /* writer blocked: the only reader goes away */
        ax_inode_put(h_r);
        h_r = NULL;
        return 0;
    default:
        return -AX_EINTR;
    }
}

static void t_blocking(void)
{
    setup("capacity=16");
    char b[64];
    wait_hook = hook;

    EQ(pipefs_pipe(sb, 0, &h_r, &h_w), 0);
    h_mode = 1;
    EQ(rd(h_r, b, 16), 2);
    EQ(memcmp(b, "hi", 2), 0);
    EQ(waits, 1);

    h_mode = 2; /* blocked read ends with EOF when the last writer closes */
    waits = 0;
    EQ(rd(h_r, b, 16), 0);
    EQ(waits, 1);
    ax_inode_put(h_r);

    /* blocked write of 40 bytes through a 16 byte ring, drained by the "other thread" */
    EQ(pipefs_pipe(sb, 0, &h_r, &h_w), 0);
    for (int i = 0; i < 40; i++) h_in[i] = (char)('A' + i % 26);
    h_mode = 3;
    h_got_len = 0;
    EQ(wr(h_w, h_in, 40), 40);
    int64_t n = rd(h_r, b, 64); /* the tail that was never drained */
    EQ(n >= 0, 1);
    memcpy(h_got + h_got_len, b, (size_t)n);
    h_got_len += (size_t)n;
    EQ(h_got_len, 40);
    EQ(memcmp(h_got, h_in, 40), 0);
    EQ(waits >= 2, 1);

    /* blocked writer whose reader disappears: nothing more is written */
    wr(h_w, "0123456789abcdef", 16); /* fill the ring */
    h_mode = 4;
    EQ(wr(h_w, "z", 1), -AX_EPIPE);

    /* an interrupted sleep returns -EINTR and leaves the pipe usable */
    ax_inode_put(h_w);
    EQ(pipefs_pipe(sb, 0, &h_r, &h_w), 0);
    h_mode = 0;
    EQ(rd(h_r, b, 4), -AX_EINTR);
    EQ(wr(h_w, "ok", 2), 2);
    EQ(rd(h_r, b, 4), 2);
    /* partial write then interrupt reports the bytes already written */
    EQ(wr(h_w, "0123456789abcdef", 16), 16);
    EQ(wr(h_w, "XY", 2), -AX_EINTR);
    ax_inode_put(h_r);
    ax_inode_put(h_w);
    teardown();
}

/* ---- named FIFOs ---- */
static ax_inode *f_node;
static ax_inode *f_extra;
static int f_mode;

static int fifo_hook(void *chan)
{
    (void)chan;
    switch (f_mode) {
    case 1: /* a writer opens while the reader sleeps in open() */
        EQ(pipefs_open_fifo(f_node, AX_O_WRONLY | AX_O_NONBLOCK, &f_extra), 0);
        return 0;
    case 2: { /* a writer opens and immediately leaves: the reader must still get through */
        ax_inode *e;
        EQ(pipefs_open_fifo(f_node, AX_O_RDWR, &e), 0);
        ax_inode_put(e);
        return 0;
    }
    case 3: /* a reader opens while the writer sleeps */
        EQ(pipefs_open_fifo(f_node, AX_O_RDONLY | AX_O_NONBLOCK, &f_extra), 0);
        return 0;
    default:
        return -AX_EINTR;
    }
}

static void t_fifo(void)
{
    setup("capacity=64");
    ax_dentry *root = ax_vfs_root(), *d;
    EQ(ax_vfs_create(root, "plain", 0644, &d), -AX_EINVAL); /* only FIFOs live here */
    EQ(ax_vfs_create(root, "myfifo", AX_S_IFIFO | 0600, &d), 0);
    EQ(AX_S_ISDIR(d->inode->mode), 0);
    EQ((d->inode->mode & AX_S_IFMT) == AX_S_IFIFO, 1);
    f_node = d->inode;
    ax_dentry *d2;
    EQ(ax_vfs_create(root, "myfifo", AX_S_IFIFO | 0600, &d2), -AX_EEXIST);
    char b[16];
    EQ(rd(f_node, b, 4), -AX_EBADF); /* the node itself is not an open end */

    ax_inode *e;
    EQ(pipefs_open_fifo(f_node, AX_O_WRONLY | AX_O_NONBLOCK, &e), -AX_ENXIO); /* no reader */
    EQ(pipefs_open_fifo(f_node, 3, &e), -AX_EINVAL);

    wait_hook = fifo_hook;
    /* blocking read open waits for a writer */
    f_mode = 1;
    waits = 0;
    ax_inode *rdr;
    EQ(pipefs_open_fifo(f_node, AX_O_RDONLY, &rdr), 0);
    EQ(waits, 1);
    EQ(wr(f_extra, "via fifo", 8), 8);
    EQ(rd(rdr, b, 16), 8);
    EQ(memcmp(b, "via fifo", 8), 0);
    ax_inode_put(f_extra);
    ax_inode_put(rdr);

    /* a writer that came and went before the reader woke: reader returns, then sees EOF */
    f_mode = 2;
    EQ(pipefs_open_fifo(f_node, AX_O_RDONLY, &rdr), 0);
    EQ(rd(rdr, b, 16), 0);
    ax_inode_put(rdr);

    /* blocking write open waits for a reader */
    f_mode = 3;
    ax_inode *wrr;
    EQ(pipefs_open_fifo(f_node, AX_O_WRONLY, &wrr), 0);
    EQ(wr(wrr, "x", 1), 1);
    EQ(rd(f_extra, b, 4), 1);
    ax_inode_put(f_extra);
    ax_inode_put(wrr);

    /* interrupted open leaves nothing counted: a later non-blocking writer open gets ENXIO */
    f_mode = 0;
    EQ(pipefs_open_fifo(f_node, AX_O_RDONLY, &rdr), -AX_EINTR);
    EQ(pipefs_open_fifo(f_node, AX_O_WRONLY | AX_O_NONBLOCK, &e), -AX_ENXIO);

    /* O_RDWR works at once and can do both directions */
    EQ(pipefs_open_fifo(f_node, AX_O_RDWR, &e), 0);
    EQ(wr(e, "loop", 4), 4);
    EQ(rd(e, b, 16), 4);
    ax_inode_put(e);

    /* nonblocking reader open with no writer succeeds; read gives EOF (no writers) */
    EQ(pipefs_open_fifo(f_node, AX_O_RDONLY | AX_O_NONBLOCK, &rdr), 0);
    EQ(rd(rdr, b, 16), 0);

    /* readdir lists FIFOs */
    ax_dirent de;
    uint64_t c = 0;
    int saw = 0;
    while (ax_vfs_readdir(root->inode, &c, &de) == 1)
        if (!strcmp(de.name, "myfifo")) { saw = 1; EQ(de.type, AX_DT_FIFO); }
    EQ(saw, 1);

    /* unlink while an end is open: the end keeps working and the node dies on last put */
    ax_inode *wend;
    EQ(pipefs_open_fifo(f_node, AX_O_WRONLY | AX_O_NONBLOCK, &wend), 0);
    EQ(ax_vfs_unlink(root, "myfifo"), 0);
    EQ(f_node->nlink, 0);
    EQ(wr(wend, "after", 5), 5);
    EQ(rd(rdr, b, 16), 5);
    ax_inode_put(wend);
    ax_inode_put(rdr);
    ax_dentry_put(d);
    ax_dentry_put(root);
    teardown();
}

/* The failure window starts after mount: ax_vfs_mount itself leaks the root inode when its
 * dentry allocation fails (VFS bug reported to W01, kernel/fs/vfs/mount.c). */
/* FIFO opened through the fd layer: the VFS open hook swaps in the per-open end inode. */
static void t_fd_open(void)
{
    setup("capacity=64");
    ax_dentry *root = ax_vfs_root(), *d;
    EQ(ax_vfs_create(root, "ff", AX_S_IFIFO | 0600, &d), 0);
    ax_fdtable *t = ax_fdtable_new();
    char b[16];
    int fr = ax_fd_open(t, d, AX_O_RDONLY | AX_O_NONBLOCK);
    EQ(fr >= 0, 1);
    int fw = ax_fd_open(t, d, AX_O_WRONLY | AX_O_NONBLOCK);
    EQ(fw >= 0, 1);
    EQ(ax_fd_write(t, fw, "fd path", 7), 7);
    EQ(ax_fd_read(t, fr, b, 16), 7);
    EQ(memcmp(b, "fd path", 7), 0);
    /* the fd of the reader holds an end inode, not the FIFO node */
    EQ(ax_fd_get(t, fr)->dentry->inode != d->inode, 1);
    EQ(ax_fd_close(t, fw), 0);
    EQ(ax_fd_read(t, fr, b, 16), 0); /* EOF: the last writer descriptor closed */
    /* fcntl(F_SETFL, O_NONBLOCK) reaches the end inode through the VFS setflags op */
    {
        int fr2 = ax_fd_open(t, d, AX_O_RDONLY | AX_O_NONBLOCK);
        int fw2 = ax_fd_open(t, d, AX_O_WRONLY | AX_O_NONBLOCK);
        EQ(ax_fd_set_flags(t, fr2, 0), 0); /* back to blocking */
        wait_hook = NULL;
        EQ(ax_fd_read(t, fr2, b, 4), -AX_EINTR); /* would block: stub scheduler interrupts */
        EQ(ax_fd_set_flags(t, fr2, AX_O_NONBLOCK), 0);
        EQ(ax_fd_read(t, fr2, b, 4), -AX_EAGAIN);
        ax_fd_close(t, fr2);
        ax_fd_close(t, fw2);
    }
    /* an open that fails (interrupted wait, no reader) consumes no descriptor */
    EQ(ax_fd_close(t, fr), 0);
    wait_hook = NULL;
    EQ(ax_fd_open(t, d, AX_O_WRONLY), -AX_EINTR);
    int again = ax_fd_open(t, d, AX_O_RDWR);
    EQ(again, 0); /* lowest free descriptor: nothing leaked by the failed open */
    EQ(ax_fd_write(t, again, "z", 1), 1);
    EQ(ax_fd_read(t, again, b, 4), 1);
    ax_fdtable_free(t);
    ax_dentry_put(d);
    ax_dentry_put(root);
    teardown();
}

static void t_pipe2(void)
{
    ax_fdtable *t = ax_fdtable_new();
    int fds[2] = { -1, -1 };
    char b[16];
    EQ(ax_pipefs_pipe2(t, fds, 0), 0);
    EQ(fds[0], 0); EQ(fds[1], 1);
    EQ(ax_fd_get_cloexec(t, 0), 0);
    EQ(ax_fd_write(t, fds[1], "pipe2", 5), 5);
    EQ(ax_fd_read(t, fds[0], b, 16), 5);
    EQ(memcmp(b, "pipe2", 5), 0);
    EQ(ax_fd_close(t, fds[1]), 0);
    EQ(ax_fd_read(t, fds[0], b, 16), 0); /* EOF through the fd layer */

    /* flags: cloexec and nonblock are applied to both descriptors */
    int g[2];
    EQ(ax_pipefs_pipe2(t, g, AX_O_CLOEXEC | AX_O_NONBLOCK), 0);
    EQ(ax_fd_get_cloexec(t, g[0]), 1); EQ(ax_fd_get_cloexec(t, g[1]), 1);
    EQ(ax_fd_read(t, g[0], b, 4), -AX_EAGAIN);
    EQ((ax_fd_get(t, g[0])->flags & AX_O_NONBLOCK) != 0, 1);
    int h[2] = { 77, 77 };
    EQ(ax_pipefs_pipe2(t, h, 0x1), -AX_EINVAL);   /* unknown flag */
    EQ(ax_pipefs_pipe2(t, h, AX_O_DIRECT), -AX_EINVAL); /* packet mode unsupported */
    EQ(h[0], 77); /* untouched on failure */
    ax_fd_close(t, g[0]); ax_fd_close(t, g[1]);
    ax_fd_close(t, fds[0]);

    /* EMFILE with exactly one free slot: the first fd is rolled back, the slot stays free */
    int keep = -1;
    {
        int p[2];
        EQ(ax_pipefs_pipe2(t, p, 0), 0);
        keep = p[0];
        ax_fd_close(t, p[1]);
    }
    int n = 1;
    while (ax_fd_dup(t, keep) >= 0) n++; /* fill the table */
    EQ(n, AX_FD_MAX);                    /* keep plus one dup per remaining slot */
    EQ(ax_fd_close(t, 7), 0);            /* free exactly one slot */
    EQ(ax_pipefs_pipe2(t, h, 0), -AX_EMFILE);
    EQ(ax_fd_dup(t, keep), 7);           /* still the lowest free slot: nothing was left installed */
    EQ(ax_fd_close(t, 7), 0);
    /* completely full */
    EQ(ax_fd_dup(t, keep), 7);
    EQ(ax_pipefs_pipe2(t, h, 0), -AX_EMFILE);
    ax_fdtable_free(t);
    EQ(host_outstanding, 0);
    host_outstanding = 0;
}

static void scenario_oom(long fail_after)
{
    static int registered;
    if (!registered) { pipefs_register(); registered = 1; }
    ax_mount *m;
    if (ax_vfs_mount("pipefs", NULL, "capacity=32", NULL, &m) != 0) return;
    host_fail_after = fail_after;
    ax_inode *r, *w;
    if (pipefs_pipe(m->sb, 0, &r, &w) == 0) {
        wr(w, "abc", 3);
        char b[4];
        rd(r, b, 4);
        ax_inode_put(r);
        ax_inode_put(w);
    }
    ax_dentry *root = ax_vfs_root(), *d;
    if (root) {
        if (ax_vfs_create(root, "f", AX_S_IFIFO | 0600, &d) == 0) {
            ax_inode *e;
            if (pipefs_open_fifo(d->inode, AX_O_RDWR, &e) == 0) ax_inode_put(e);
            ax_dentry_put(d);
            ax_vfs_unlink(root, "f");
        }
        ax_dentry_put(root);
    }
    host_fail_after = -1;
    ax_vfs_umount(m);
}

static void t_oom(void)
{
    wait_hook = NULL;
    long leaked = 0;
    for (long k = 0; k < 120; k++) {
        scenario_oom(k);
        host_fail_after = -1;
        if (host_outstanding != 0) { leaked++; host_outstanding = 0; }
    }
    EQ(leaked, 0);
}

/* poll through the VFS dispatcher on real pipe descriptors and FIFOs */
static void t_poll(void)
{
    setup("capacity=8192");
    ax_fdtable *t = ax_fdtable_new();
    int fds[2];
    struct ax_poll_table pt;
    const unsigned IN = AX_POLLIN | AX_POLLRDNORM, OUT = AX_POLLOUT | AX_POLLWRNORM, both = IN | OUT;
    char b[8192];
    memset(b, 'x', sizeof b);
    EQ(ax_pipefs_pipe2(t, fds, 0), 0);
    ax_file *r = ax_fd_get(t, fds[0]), *w = ax_fd_get(t, fds[1]);

    /* empty pipe: the writer is ready, the reader is not and is not hung up */
    EQ(ax_vfs_poll(r, both, NULL), 0);
    EQ(ax_vfs_poll(w, both, NULL), OUT);
    /* each end registers the channel the other side wakes */
    memset(&pt, 0, sizeof pt);
    ax_vfs_poll(r, IN, &pt);
    EQ(pt.n, 1);
    void *rch = pt.chan[0];
    memset(&pt, 0, sizeof pt);
    ax_vfs_poll(w, OUT, &pt);
    EQ(pt.n, 1);
    void *wch = pt.chan[0];
    EQ(rch != wch, 1);
    wakes = 0; last_woken = NULL;
    EQ(ax_fd_write(t, fds[1], "abc", 3), 3);
    EQ(last_woken == rch, 1);                                   /* data wakes the reader's channel */
    EQ(ax_vfs_poll(r, both, NULL), IN);
    EQ(ax_vfs_poll(r, AX_POLLOUT, NULL), 0);                    /* IN only reported when asked for */
    EQ(ax_fd_read(t, fds[0], b, 3), 3);
    last_woken = NULL;
    EQ(ax_vfs_poll(r, IN, NULL), 0);

    /* writer gone: data plus HUP, then HUP alone (reads give EOF) */
    EQ(ax_fd_write(t, fds[1], "zz", 2), 2);
    EQ(ax_fd_close(t, fds[1]), 0);
    EQ(ax_vfs_poll(r, IN, NULL), IN | AX_POLLHUP);
    EQ(ax_fd_read(t, fds[0], b, 8), 2);
    EQ(ax_vfs_poll(r, IN, NULL), AX_POLLHUP);
    EQ(ax_vfs_poll(r, 0, NULL), AX_POLLHUP);                    /* HUP is reported even if not asked for */
    EQ(ax_fd_close(t, fds[0]), 0);

    /* reader gone: the writer sees ERR (the next write is EPIPE) and may still be "writable" */
    EQ(ax_pipefs_pipe2(t, fds, 0), 0);
    w = ax_fd_get(t, fds[1]);
    EQ(ax_fd_close(t, fds[0]), 0);
    EQ(ax_vfs_poll(w, OUT, NULL), OUT | AX_POLLERR);
    EQ(ax_vfs_poll(w, 0, NULL), AX_POLLERR);
    EQ(ax_fd_write(t, fds[1], "x", 1), -AX_EPIPE);
    EQ(ax_fd_close(t, fds[1]), 0);

    /* a named FIFO (ring capacity 8192): full, partial drain, PIPE_BUF rule */
    ax_dentry *root = ax_vfs_root(), *fifo;
    EQ(ax_vfs_create(root, "cap", AX_S_IFIFO | 0600, &fifo), 0);
    {
        int cr = ax_fd_open(t, fifo, AX_O_RDONLY | AX_O_NONBLOCK), cw = ax_fd_open(t, fifo, AX_O_WRONLY | AX_O_NONBLOCK);
        EQ(cr >= 0 && cw >= 0, 1);
        ax_file *fr_ = ax_fd_get(t, cr), *fw_ = ax_fd_get(t, cw);
        EQ(ax_fd_write(t, cw, b, 8192), 8192);
        EQ(ax_vfs_poll(fw_, OUT, NULL), 0);                       /* full */
        EQ(ax_vfs_poll(fr_, IN, NULL), IN);
        EQ(ax_fd_read(t, cr, b, 4000), 4000);
        struct ax_poll_table p2;
        memset(&p2, 0, sizeof p2);
        EQ(ax_vfs_poll(fw_, OUT, &p2), 0);                        /* 4000 free < PIPE_BUF (4096) */
        EQ(p2.n, 1);
        last_woken = NULL;
        EQ(ax_fd_read(t, cr, b, 96), 96);
        EQ(last_woken == p2.chan[0], 1);                          /* draining wakes the channel the writer registered */
        EQ(ax_vfs_poll(fw_, OUT, NULL), OUT);                     /* 4096 free */
        EQ(ax_fd_read(t, cr, b, 8192), 8192 - 4096);
        EQ(ax_fd_close(t, cw), 0);
        EQ(ax_fd_close(t, cr), 0);
    }
    ax_dentry_put(fifo);
    EQ(ax_vfs_unlink(root, "cap"), 0);

    /* a reader opened before any writer is not hung up; after a writer came and went it is */
    EQ(ax_vfs_create(root, "ff", AX_S_IFIFO | 0600, &fifo), 0);
    int fr = ax_fd_open(t, fifo, AX_O_RDONLY | AX_O_NONBLOCK);
    EQ(fr >= 0, 1);
    EQ(ax_vfs_poll(ax_fd_get(t, fr), IN, NULL), 0);             /* no writer yet: nothing, not HUP */
    int fw = ax_fd_open(t, fifo, AX_O_WRONLY | AX_O_NONBLOCK);
    EQ(fw >= 0, 1);
    EQ(ax_vfs_poll(ax_fd_get(t, fr), IN, NULL), 0);             /* writer present */
    EQ(ax_vfs_poll(ax_fd_get(t, fw), OUT, NULL), OUT);
    EQ(ax_fd_write(t, fw, "q", 1), 1);
    EQ(ax_fd_close(t, fw), 0);
    EQ(ax_vfs_poll(ax_fd_get(t, fr), IN, NULL), IN | AX_POLLHUP);
    EQ(ax_fd_read(t, fr, b, 4), 1);
    EQ(ax_vfs_poll(ax_fd_get(t, fr), IN, NULL), AX_POLLHUP);
    EQ(ax_fd_close(t, fr), 0);
    /* O_RDWR end: never hung up, never errored */
    int rw = ax_fd_open(t, fifo, AX_O_RDWR);
    EQ(ax_vfs_poll(ax_fd_get(t, rw), both, NULL), OUT);
    EQ(ax_fd_close(t, rw), 0);
    ax_dentry_put(fifo);
    EQ(ax_vfs_unlink(root, "ff"), 0);
    /* the root directory: default semantics */
    EQ(ax_vfs_poll(NULL, IN, NULL), AX_POLLNVAL);
    ax_dentry_put(root);
    ax_fdtable_free(t);
    teardown();
}

int main(void)
{
    struct { const char *name; void (*fn)(void); } tests[] = {
        { "basic + wraparound", t_basic }, { "EOF and EPIPE", t_eof_epipe },
        { "dup/fork semantics", t_dup_semantics }, { "nonblocking", t_nonblock },
        { "blocking (hooked)", t_blocking }, { "named FIFOs", t_fifo }, { "FIFO via fd open hook", t_fd_open }, { "pipe2 entry point", t_pipe2 }, { "poll", t_poll }, { "oom injection", t_oom },
    };
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-22s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    printf("pipefs: %d checks, %d failures\n", checks, failures);
    fflush(stdout);
    return failures != 0;
}
