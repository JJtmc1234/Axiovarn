/* SPDX-License-Identifier: MIT */
/* Lock release through the real VFS close hooks, with tmpfs underneath. Host unit tests. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lock_vfs.h"
#include "host_alloc.h"

int tmpfs_register(void);

static int checks, failures;
void ax_log(int l, const char *f, ...) { (void)l; (void)f; }
void ax_panic(const char *f, ...)
{
    va_list a; va_start(a, f); fprintf(stderr, "PANIC: "); vfprintf(stderr, f, a); va_end(a);
    fputc('\n', stderr); abort();
}
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("  FAIL line %d: %s == %lld, want %lld\n", __LINE__, #a, _a, _b); } } while (0)

static int (*wait_hook)(void);
static int waits;
int ax_wait_until(void *chan, int (*cond)(void *), void *arg)
{
    (void)chan;
    if (cond(arg)) return 0;
    waits++;
    if (!wait_hook || waits > 20) return -AX_EINTR;
    return wait_hook();
}
static int wakes;
void ax_wake(void *chan) { (void)chan; wakes++; }

static lockmgr *m;
static ax_dentry *root, *file;
static ax_mount *mnt;

static ax_fdtable *proc(uint64_t id)
{
    ax_fdtable *t = ax_fdtable_new();
    ax_fdtable_set_owner(t, id);
    return t;
}

static void setup(void)
{
    static int reg;
    if (!reg) { EQ(tmpfs_register(), 0); reg = 1; }
    EQ(ax_vfs_mount("tmpfs", NULL, NULL, NULL, &mnt), 0);
    root = ax_vfs_root();
    EQ(ax_vfs_create(root, "f", 0644, &file), 0);
    m = lockmgr_new();
    EQ(lock_vfs_install(m), 0);
    wait_hook = NULL;
    waits = 0;
}

static void teardown(void)
{
    lock_vfs_uninstall();
    EQ(lockmgr_lock_count(m), 0);
    lockmgr_free(m);
    ax_dentry_put(file);
    ax_dentry_put(root);
    EQ(ax_vfs_umount(mnt), 0);
    EQ(host_outstanding, 0);
    host_outstanding = 0;
}

/* ---- scripted "other thread" for blocked waiters ---- */
static ax_fdtable *h_close_t;
static int h_close_fd;
static int h_closed;
static int h_close_hook(void)
{
    if (!h_closed) {
        h_closed = 1;
        ax_fd_close(h_close_t, h_close_fd); /* releases through the close hook, wakes waiters */
    }
    return 0;
}

static ax_fdtable *h_exit_t;
static int h_exit_hook(void)
{
    ax_fd_exit(h_exit_t);
    h_exit_t = NULL;
    return 0;
}

static void t_posix_close(void)
{
    setup();
    ax_fdtable *a = proc(1), *b = proc(2);
    int fa = ax_fd_open(a, file, AX_O_RDWR), fb = ax_fd_open(b, file, AX_O_RDWR);
    EQ(lock_vfs_posix_set(m, a, fa, LK_WR, 0, 10, 0), 0);
    EQ(lock_vfs_posix_set(m, b, fb, LK_RD, 5, 1, 0), -AX_EAGAIN);
    lock_info li;
    EQ(lock_vfs_posix_get(m, b, fb, LK_RD, 0, 0, &li), 0);
    EQ(li.type, LK_WR); EQ(li.owner, 1);

    /* B blocks; "A" closes its descriptor meanwhile: the lock is released and B gets it */
    h_close_t = a; h_close_fd = fa; h_closed = 0;
    wait_hook = h_close_hook;
    EQ(lock_vfs_posix_set(m, b, fb, LK_RD, 5, 1, 1), 0);
    EQ(waits, 1);
    EQ(lockmgr_waiter_count(m), 0);
    EQ(lockmgr_lock_count(m), 1); /* only B's lock is left */
    wait_hook = NULL;

    /* Unix gotcha: closing a DIFFERENT descriptor of the same file drops the process's locks */
    int fb2 = ax_fd_open(b, file, AX_O_RDWR);
    EQ(ax_fd_close(b, fb2), 0);
    EQ(lockmgr_lock_count(m), 0);

    /* access mode check */
    int fro = ax_fd_open(b, file, AX_O_RDONLY);
    EQ(lock_vfs_posix_set(m, b, fro, LK_WR, 0, 1, 0), -AX_EBADF);
    EQ(lock_vfs_posix_set(m, b, fro, LK_RD, 0, 1, 0), 0);
    EQ(lock_vfs_posix_set(m, b, 99, LK_RD, 0, 1, 0), -AX_EBADF);
    ax_fdtable_free(b);   /* each fd in a freed table runs the close hook too */
    ax_fdtable_free(a);
    teardown();
}

static void t_posix_fork_and_exit(void)
{
    setup();
    ax_fdtable *p = proc(1);
    int fd = ax_fd_open(p, file, AX_O_RDWR);
    EQ(lock_vfs_posix_set(m, p, fd, LK_WR, 0, 0, 0), 0);
    /* fork: the child shares the open file description but is another process (owner 3) */
    ax_fdtable *c = ax_fdtable_clone(p);
    ax_fdtable_set_owner(c, 3);
    lock_info li;
    EQ(lock_vfs_posix_get(m, c, fd, LK_WR, 0, 1, &li), 0);
    EQ(li.type, LK_WR); EQ(li.owner, 1); /* POSIX locks are not inherited */
    EQ(ax_fd_close(c, fd), 0);           /* the child's close must not drop the parent's lock */
    EQ(lockmgr_lock_count(m), 1);
    /* process 3 blocks for the lock; process 1 exits and releases everything */
    int fc2 = ax_fd_open(c, file, AX_O_RDWR);
    h_exit_t = p;
    wait_hook = h_exit_hook;
    EQ(lock_vfs_posix_set(m, c, fc2, LK_WR, 0, 4, 1), 0);
    EQ(waits, 1);
    EQ(lockmgr_lock_count(m), 1);
    wait_hook = NULL;
    ax_fdtable_free(p); /* already exited: only frees; no lock of owner 1 is left */
    ax_fd_exit(c);
    ax_fdtable_free(c); // exit closes the descriptors; the table itself is still the caller's
    teardown();
}

static void t_flock_ofd(void)
{
    setup();
    ax_fdtable *a = proc(1), *b = proc(2);
    int f1 = ax_fd_open(a, file, AX_O_RDWR);
    int f2 = ax_fd_dup(a, f1);   /* same open file description */
    int fb = ax_fd_open(b, file, AX_O_RDWR);
    EQ(lock_vfs_flock(m, a, f1, AX_LOCK_EX | AX_LOCK_NB), 0);
    EQ(lock_vfs_flock(m, a, f2, AX_LOCK_EX | AX_LOCK_NB), 0);   /* same description: no conflict */
    EQ(lock_vfs_flock(m, b, fb, AX_LOCK_SH | AX_LOCK_NB), -AX_EAGAIN);
    EQ(ax_fd_close(a, f1), 0);   /* not the last reference: lock stays */
    EQ(lock_vfs_flock(m, b, fb, AX_LOCK_SH | AX_LOCK_NB), -AX_EAGAIN);
    /* B blocks on the flock; the last close of the description releases it */
    h_close_t = a; h_close_fd = f2; h_closed = 0;
    wait_hook = h_close_hook;
    EQ(lock_vfs_flock(m, b, fb, AX_LOCK_SH), 0);
    EQ(waits, 1);
    wait_hook = NULL;
    /* a fork child shares the description, so a flock taken by the parent is the child's too */
    ax_fdtable *c = ax_fdtable_clone(b);
    ax_fdtable_set_owner(c, 4);
    EQ(lock_vfs_flock(m, c, fb, AX_LOCK_UN), 0); /* releases the shared lock */
    EQ(lockmgr_lock_count(m), 0);
    ax_fdtable_free(c);
    ax_fdtable_free(b);
    ax_fdtable_free(a);
    teardown();
}

int main(void)
{
    struct { const char *name; void (*fn)(void); } tests[] = {
        { "posix close hook", t_posix_close }, { "fork and exit", t_posix_fork_and_exit },
        { "flock ofd lifetime", t_flock_ofd },
    };
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-22s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    printf("lock_vfs: %d checks, %d failures\n", checks, failures);
    fflush(stdout);
    return failures != 0;
}
