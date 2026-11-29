/* SPDX-License-Identifier: MIT */
/* Host unit tests for the tmpfs core (tmpfs.c). These are unit tests, not kernel tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ax/abi_types.h>
#include "tmpfs.h"
#include "host_alloc.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); checks++; \
    if (_a != _b) { failures++; printf("  FAIL %s:%d: %s == %lld, want %s == %lld\n", \
    __FILE__, __LINE__, #a, _a, #b, _b); } } while (0)

static tmpfs_fs *newfs(uint64_t max)
{
    tmpfs_fs *fs;
    EQ(tmpfs_create_fs(max, &fs), 0);
    return fs;
}

/* helper: create regular file, drop reference */
static void mkfile(tmpfs_node *d, const char *name)
{
    tmpfs_node *n;
    EQ(tmpfs_create(d, name, 0644, &n), 0);
    tmpfs_release(n);
}

static tmpfs_node *look(tmpfs_node *d, const char *name)
{
    tmpfs_node *n = NULL;
    int r = tmpfs_lookup(d, name, &n);
    if (r) return NULL;
    return n;
}

static uint32_t nlink_of(tmpfs_node *n)
{
    tmpfs_statbuf st;
    tmpfs_stat(n, &st);
    return st.nlink;
}

static void t_rw(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *f;
    EQ(tmpfs_create(root, "a", 0600, &f), 0);
    char buf[10000], want[10000];
    for (int i = 0; i < 10000; i++) want[i] = (char)(i * 7 + 1);
    EQ(tmpfs_write(f, 0, want, sizeof want), 10000);
    memset(buf, 0, sizeof buf);
    EQ(tmpfs_read(f, 0, buf, sizeof buf), 10000);
    CHECK(memcmp(buf, want, sizeof buf) == 0);
    EQ(tmpfs_used_pages(fs), 3);
    /* partial read straddling page boundary */
    memset(buf, 0, sizeof buf);
    EQ(tmpfs_read(f, 4090, buf, 20), 20);
    CHECK(memcmp(buf, want + 4090, 20) == 0);
    /* read past EOF */
    EQ(tmpfs_read(f, 10000, buf, 10), 0);
    EQ(tmpfs_read(f, 99999, buf, 10), 0);
    EQ(tmpfs_read(f, 9990, buf, 100), 10);
    /* overwrite in the middle */
    EQ(tmpfs_write(f, 5000, "HELLO", 5), 5);
    EQ(tmpfs_read(f, 4998, buf, 9), 9);
    CHECK(memcmp(buf, want + 4998, 2) == 0 && memcmp(buf + 2, "HELLO", 5) == 0);
    tmpfs_statbuf st;
    tmpfs_stat(f, &st);
    EQ(st.size, 10000);
    EQ(st.mode, TMPFS_S_IFREG | 0600);
    /* sparse: write far away, hole reads zeros and costs no pages */
    EQ(tmpfs_write(f, 1000000, "Z", 1), 1);
    EQ(tmpfs_used_pages(fs), 4);
    memset(buf, 0xAA, 100);
    EQ(tmpfs_read(f, 500000, buf, 100), 100);
    for (int i = 0; i < 100; i++) CHECK(buf[i] == 0);
    EQ(tmpfs_write(f, 0, buf, 0), 0);
    /* wrong types */
    tmpfs_node *d;
    EQ(tmpfs_mkdir(root, "d", 0755, &d), 0);
    EQ(tmpfs_read(d, 0, buf, 1), -TMPFS_EISDIR);
    EQ(tmpfs_write(d, 0, buf, 1), -TMPFS_EISDIR);
    EQ(tmpfs_truncate(d, 0), -TMPFS_EISDIR);
    EQ(tmpfs_write(f, UINT64_MAX - 3, "abcdefgh", 8), -TMPFS_EFBIG);
    tmpfs_release(d);
    tmpfs_release(f);
    tmpfs_destroy_fs(fs);
}

static void t_truncate(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *f;
    EQ(tmpfs_create(root, "t", 0644, &f), 0);
    char one[9000];
    memset(one, 'x', sizeof one);
    tmpfs_write(f, 0, one, sizeof one);
    EQ(tmpfs_used_pages(fs), 3);
    EQ(tmpfs_truncate(f, 5000), 0);
    EQ(tmpfs_used_pages(fs), 2);
    EQ(tmpfs_truncate(f, 100), 0);
    EQ(tmpfs_used_pages(fs), 1);
    /* grow again: the bytes between 100 and 9000 must read as zero, not stale 'x' */
    EQ(tmpfs_truncate(f, 9000), 0);
    char buf[9000];
    EQ(tmpfs_read(f, 0, buf, sizeof buf), 9000);
    int ok = 1;
    for (int i = 0; i < 100; i++) ok &= buf[i] == 'x';
    for (int i = 100; i < 9000; i++) ok &= buf[i] == 0;
    CHECK(ok);
    EQ(tmpfs_truncate(f, 0), 0);
    EQ(tmpfs_used_pages(fs), 0);
    EQ(tmpfs_read(f, 0, buf, 10), 0);
    tmpfs_release(f);
    tmpfs_destroy_fs(fs);
}

static void t_dirs(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *a, *b;
    EQ(nlink_of(root), 2);
    EQ(tmpfs_mkdir(root, "a", 0755, &a), 0);
    EQ(nlink_of(root), 3);
    EQ(nlink_of(a), 2);
    EQ(tmpfs_mkdir(a, "b", 0700, &b), 0);
    EQ(nlink_of(a), 3);
    EQ(tmpfs_mkdir(a, "b", 0700, &b), -TMPFS_EEXIST);
    mkfile(a, "f");
    EQ(tmpfs_rmdir(root, "a"), -TMPFS_ENOTEMPTY);
    EQ(tmpfs_rmdir(a, "f"), -TMPFS_ENOTDIR);
    EQ(tmpfs_unlink(root, "a"), -TMPFS_EISDIR);
    /* "." and ".." resolve */
    tmpfs_node *x = look(a, "..");
    CHECK(x == root);
    tmpfs_release(x);
    x = look(root, "..");
    CHECK(x == root);
    tmpfs_release(x);
    x = look(a, ".");
    CHECK(x == a);
    tmpfs_release(x);
    EQ(tmpfs_unlink(a, "f"), 0);
    tmpfs_node *bb = look(a, "b");
    CHECK(bb != NULL);
    tmpfs_release(bb);
    tmpfs_release(b); /* the reference from the first mkdir */
    EQ(tmpfs_rmdir(a, "b"), 0);
    EQ(nlink_of(a), 2);
    EQ(tmpfs_rmdir(root, "a"), 0);
    EQ(nlink_of(root), 2);
    /* removed-but-open dir refuses new entries */
    tmpfs_node *dummy;
    EQ(tmpfs_create(a, "g", 0644, &dummy), -TMPFS_ENOENT);
    EQ(tmpfs_mkdir(a, "g", 0644, &dummy), -TMPFS_ENOENT);
    EQ(nlink_of(a), 0);
    tmpfs_release(a);
    EQ(tmpfs_node_count(fs), 1);
    /* lookup in a regular file */
    mkfile(root, "r");
    tmpfs_node *r = look(root, "r");
    EQ(tmpfs_lookup(r, "x", &dummy), -TMPFS_ENOTDIR);
    EQ(tmpfs_create(r, "x", 0644, &dummy), -TMPFS_ENOTDIR);
    tmpfs_release(r);
    tmpfs_destroy_fs(fs);
}

static void t_times(void)
{
    host_now = 100;
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *f, *d;
    tmpfs_statbuf st, rt;
    host_now = 200;
    EQ(tmpfs_create(root, "f", 0644, &f), 0);
    tmpfs_stat(f, &st);
    EQ(st.atime, 200); EQ(st.mtime, 200); EQ(st.ctime, 200);
    tmpfs_stat(root, &rt);
    EQ(rt.mtime, 200); EQ(rt.ctime, 200); /* parent changed */
    host_now = 300;
    tmpfs_write(f, 0, "x", 1);
    tmpfs_stat(f, &st);
    EQ(st.mtime, 300); EQ(st.ctime, 300); EQ(st.atime, 200);
    host_now = 400;
    char b[1];
    tmpfs_read(f, 0, b, 1);
    tmpfs_stat(f, &st);
    EQ(st.atime, 400); EQ(st.mtime, 300);
    host_now = 500;
    EQ(tmpfs_chmod(f, 0600), 0);
    tmpfs_stat(f, &st);
    EQ(st.ctime, 500); EQ(st.mtime, 300);
    host_now = 600;
    EQ(tmpfs_link(root, "g", f), 0);
    tmpfs_stat(f, &st);
    tmpfs_stat(root, &rt);
    EQ(st.ctime, 600); EQ(rt.mtime, 600);
    host_now = 700;
    EQ(tmpfs_utimes(f, 3, 11, 22), 0);
    tmpfs_stat(f, &st);
    EQ(st.atime, 11); EQ(st.mtime, 22); EQ(st.ctime, 700);
    EQ(tmpfs_utimes(f, 2, 99, 33), 0); /* only mtime requested */
    tmpfs_stat(f, &st);
    EQ(st.atime, 11); EQ(st.mtime, 33);
    host_now = 800;
    EQ(tmpfs_unlink(root, "g"), 0);
    tmpfs_stat(f, &st);
    tmpfs_stat(root, &rt);
    EQ(st.ctime, 800); EQ(rt.mtime, 800);
    EQ(tmpfs_mkdir(root, "d", 0755, &d), 0);
    host_now = 900;
    EQ(tmpfs_rename(root, "f", d, "f2"), 0);
    tmpfs_stat(d, &rt);
    tmpfs_stat(f, &st);
    EQ(rt.mtime, 900); EQ(st.ctime, 900);
    host_now = 1000;
    tmpfs_release(d);
    tmpfs_release(f);
    tmpfs_destroy_fs(fs);
}

static void t_mknod(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *n;
    tmpfs_statbuf st;
    EQ(tmpfs_mknod(root, "console", TMPFS_S_IFCHR | 0600, AX_MKDEV(5, 1), &n), 0);
    tmpfs_stat(n, &st);
    EQ(st.mode, TMPFS_S_IFCHR | 0600); EQ(st.rdev, AX_MKDEV(5, 1)); EQ(st.nlink, 1);
    char b[4];
    EQ(tmpfs_read(n, 0, b, 4), -TMPFS_EINVAL); /* no data: the device provider does the I/O */
    tmpfs_release(n);
    EQ(tmpfs_mknod(root, "sda", TMPFS_S_IFBLK | 0660, AX_MKDEV(8, 0), &n), 0);
    tmpfs_stat(n, &st);
    EQ(st.mode, TMPFS_S_IFBLK | 0660); EQ(st.rdev, AX_MKDEV(8, 0));
    tmpfs_release(n);
    EQ(tmpfs_mknod(root, "ff", TMPFS_S_IFIFO | 0644, 0x1234, &n), 0);
    tmpfs_stat(n, &st);
    EQ(st.mode, TMPFS_S_IFIFO | 0644); EQ(st.rdev, 0); /* rdev ignored for FIFOs */
    EQ(tmpfs_link(root, "ff2", n), 0); /* hard links to special nodes are fine */
    EQ(nlink_of(n), 2);
    tmpfs_release(n);
    EQ(tmpfs_mknod(root, "sock", TMPFS_S_IFSOCK | 0700, 0, &n), 0);
    tmpfs_release(n);
    EQ(tmpfs_mknod(root, "reg", TMPFS_S_IFREG | 0644, 0, &n), 0);
    tmpfs_stat(n, &st);
    EQ(st.mode, TMPFS_S_IFREG | 0644);
    tmpfs_release(n);
    EQ(tmpfs_mknod(root, "d", TMPFS_S_IFDIR | 0755, 0, &n), -TMPFS_EINVAL);
    EQ(tmpfs_mknod(root, "x", 0, 0, &n), -TMPFS_EINVAL);        /* no type bits */
    EQ(tmpfs_mknod(root, "console", TMPFS_S_IFCHR, 1, &n), -TMPFS_EEXIST);
    EQ(tmpfs_mknod(root, "a/b", TMPFS_S_IFCHR, 1, &n), -TMPFS_EINVAL);
    /* readdir reports the types; rename and unlink work like for any non directory */
    tmpfs_dirent e;
    uint64_t c = 0;
    int chr = 0, blk = 0, fifo = 0, sock = 0;
    while (tmpfs_readdir(root, &c, &e) == 1) {
        if (!strcmp(e.name, "console")) chr = e.type == TMPFS_S_IFCHR;
        if (!strcmp(e.name, "sda")) blk = e.type == TMPFS_S_IFBLK;
        if (!strcmp(e.name, "ff")) fifo = e.type == TMPFS_S_IFIFO;
        if (!strcmp(e.name, "sock")) sock = e.type == TMPFS_S_IFSOCK;
    }
    EQ(chr && blk && fifo && sock, 1);
    EQ(tmpfs_rename(root, "console", root, "tty"), 0);
    EQ(tmpfs_unlink(root, "tty"), 0);
    tmpfs_destroy_fs(fs);
}

static void t_names(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *n;
    EQ(tmpfs_create(root, "", 0644, &n), -TMPFS_EINVAL);
    EQ(tmpfs_create(root, ".", 0644, &n), -TMPFS_EINVAL);
    EQ(tmpfs_create(root, "..", 0644, &n), -TMPFS_EINVAL);
    EQ(tmpfs_create(root, "a/b", 0644, &n), -TMPFS_EINVAL);
    char longname[300];
    memset(longname, 'n', sizeof longname);
    longname[255] = 0;
    EQ(tmpfs_create(root, longname, 0644, &n), 0);
    tmpfs_release(n);
    longname[255] = 'n';
    longname[256] = 0;
    EQ(tmpfs_create(root, longname, 0644, &n), -TMPFS_ENAMETOOLONG);
    EQ(tmpfs_lookup(root, "nope", &n), -TMPFS_ENOENT);
    EQ(tmpfs_unlink(root, "nope"), -TMPFS_ENOENT);
    /* names that merely start with dots are fine */
    EQ(tmpfs_create(root, "...", 0644, &n), 0);
    tmpfs_release(n);
    EQ(tmpfs_create(root, ".hidden", 0644, &n), 0);
    tmpfs_release(n);
    tmpfs_destroy_fs(fs);
}

static void t_links(void)
{
    tmpfs_fs *fs = newfs(0), *fs2 = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *f, *d, *s;
    EQ(tmpfs_create(root, "orig", 0644, &f), 0);
    tmpfs_write(f, 0, "data", 4);
    EQ(tmpfs_link(root, "alias", f), 0);
    EQ(nlink_of(f), 2);
    EQ(tmpfs_link(root, "alias", f), -TMPFS_EEXIST);
    tmpfs_node *g = look(root, "alias");
    CHECK(g == f);
    tmpfs_release(g);
    EQ(tmpfs_unlink(root, "orig"), 0);
    EQ(nlink_of(f), 1);
    char b[8];
    EQ(tmpfs_read(f, 0, b, 8), 4);
    EQ(tmpfs_mkdir(root, "d", 0755, &d), 0);
    EQ(tmpfs_link(root, "dlink", d), -TMPFS_EPERM);
    EQ(tmpfs_link(d, "inner", f), 0);
    EQ(nlink_of(f), 2);
    EQ(tmpfs_link(tmpfs_root(fs2), "x", f), -TMPFS_EXDEV);
    /* symlinks */
    EQ(tmpfs_symlink(root, "sl", "/some/target", &s), 0);
    char lb[64];
    EQ(tmpfs_readlink(s, lb, sizeof lb), 12);
    CHECK(memcmp(lb, "/some/target", 12) == 0);
    EQ(tmpfs_readlink(s, lb, 5), 5);
    CHECK(memcmp(lb, "/some", 5) == 0);
    tmpfs_statbuf st;
    tmpfs_stat(s, &st);
    EQ(st.mode, TMPFS_S_IFLNK | 0777);
    EQ(st.size, 12);
    EQ(tmpfs_readlink(f, lb, sizeof lb), -TMPFS_EINVAL);
    EQ(tmpfs_read(s, 0, lb, 1), -TMPFS_EINVAL);
    EQ(tmpfs_symlink(root, "e", "", &s), -TMPFS_ENOENT);
    EQ(tmpfs_symlink(root, "sl", "x", &s), -TMPFS_EEXIST);
    /* a hard link to a symlink is allowed */
    tmpfs_node *s2 = look(root, "sl");
    EQ(tmpfs_link(root, "sl2", s2), 0);
    tmpfs_release(s2);
    tmpfs_release(s);
    tmpfs_release(d);
    tmpfs_release(f);
    tmpfs_destroy_fs(fs);
    tmpfs_destroy_fs(fs2);
}

static void t_unlink_open(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *f;
    EQ(tmpfs_create(root, "tmp", 0644, &f), 0);
    tmpfs_write(f, 0, "still here", 10);
    EQ(tmpfs_unlink(root, "tmp"), 0);
    EQ(nlink_of(f), 0);
    char b[16];
    EQ(tmpfs_read(f, 0, b, 16), 10);
    EQ(tmpfs_used_pages(fs), 1);
    EQ(tmpfs_node_count(fs), 2);
    tmpfs_node *l;
    CHECK(tmpfs_link(root, "resurrect", f) == -TMPFS_ENOENT);
    tmpfs_release(f);
    EQ(tmpfs_node_count(fs), 1);
    EQ(tmpfs_used_pages(fs), 0);
    tmpfs_destroy_fs(fs);
    (void)l;
}

static void t_rename(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *a, *b, *f, *x;
    EQ(tmpfs_mkdir(root, "a", 0755, &a), 0);
    EQ(tmpfs_mkdir(root, "b", 0755, &b), 0);
    EQ(tmpfs_create(a, "f", 0644, &f), 0);
    tmpfs_write(f, 0, "F", 1);
    /* same dir */
    EQ(tmpfs_rename(a, "f", a, "g"), 0);
    EQ(tmpfs_lookup(a, "f", &x), -TMPFS_ENOENT);
    x = look(a, "g");
    CHECK(x == f);
    tmpfs_release(x);
    /* cross dir */
    EQ(tmpfs_rename(a, "g", b, "h"), 0);
    x = look(b, "h");
    CHECK(x == f);
    tmpfs_release(x);
    EQ(nlink_of(f), 1);
    /* replace an existing file: victim disappears */
    tmpfs_node *v;
    EQ(tmpfs_create(b, "victim", 0644, &v), 0);
    tmpfs_write(v, 0, "V", 1);
    EQ(tmpfs_rename(b, "h", b, "victim"), 0);
    EQ(nlink_of(v), 0);
    tmpfs_release(v);
    x = look(b, "victim");
    CHECK(x == f);
    tmpfs_release(x);
    /* rename onto itself and onto another name of the same node: no-op, both survive */
    EQ(tmpfs_rename(b, "victim", b, "victim"), 0);
    EQ(tmpfs_link(b, "twin", f), 0);
    EQ(tmpfs_rename(b, "victim", b, "twin"), 0);
    x = look(b, "victim");
    CHECK(x == f);
    tmpfs_release(x);
    EQ(nlink_of(f), 2);
    tmpfs_release(f);
    EQ(tmpfs_unlink(b, "victim"), 0);
    EQ(tmpfs_unlink(b, "twin"), 0);
    /* directories */
    tmpfs_node *sub;
    EQ(tmpfs_mkdir(a, "sub", 0755, &sub), 0);
    EQ(tmpfs_mkdir(sub, "deep", 0755, &x), 0);
    tmpfs_release(x);
    EQ(nlink_of(a), 3);
    EQ(nlink_of(b), 2);
    EQ(tmpfs_rename(a, "sub", b, "moved"), 0);
    EQ(nlink_of(a), 2);
    EQ(nlink_of(b), 3);
    x = look(sub, "..");
    CHECK(x == b); /* ".." follows the move */
    tmpfs_release(x);
    /* into own subtree / into itself */
    tmpfs_node *deep = look(sub, "deep");
    EQ(tmpfs_rename(b, "moved", deep, "loop"), -TMPFS_EINVAL);
    EQ(tmpfs_rename(b, "moved", sub, "loop"), -TMPFS_EINVAL);
    tmpfs_release(deep);
    /* dir over file, file over dir */
    mkfile(root, "file");
    EQ(tmpfs_rename(b, "moved", root, "file"), -TMPFS_ENOTDIR);
    EQ(tmpfs_rename(root, "file", b, "moved"), -TMPFS_EISDIR);
    /* dir over non-empty dir, dir over empty dir */
    tmpfs_node *e;
    EQ(tmpfs_mkdir(root, "empty", 0755, &e), 0);
    EQ(tmpfs_rename(root, "empty", b, "moved"), -TMPFS_ENOTEMPTY);
    EQ(tmpfs_mkdir(root, "src", 0755, &x), 0);
    tmpfs_release(x);
    EQ(tmpfs_rename(root, "src", root, "empty"), 0);
    EQ(nlink_of(e), 0);
    tmpfs_release(e);
    EQ(nlink_of(root), 5); /* 2 + a, b, empty(src) */
    /* errors */
    EQ(tmpfs_rename(root, "ghost", root, "x"), -TMPFS_ENOENT);
    EQ(tmpfs_rename(root, "a", root, "bad/name"), -TMPFS_EINVAL);
    tmpfs_release(sub);
    tmpfs_release(a);
    tmpfs_release(b);
    tmpfs_destroy_fs(fs);
}

static void t_readdir(void)
{
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *root = tmpfs_root(fs), *d;
    EQ(tmpfs_mkdir(root, "d", 0755, &d), 0);
    char nm[3] = { 'f', 0, 0 };
    for (int i = 0; i < 6; i++) {
        nm[1] = (char)('0' + i);
        mkfile(d, nm);
    }
    tmpfs_dirent e;
    uint64_t c = 0;
    EQ(tmpfs_readdir(d, &c, &e), 1);
    CHECK(strcmp(e.name, ".") == 0 && e.type == TMPFS_S_IFDIR);
    EQ(tmpfs_readdir(d, &c, &e), 1);
    CHECK(strcmp(e.name, "..") == 0);
    EQ(e.ino, tmpfs_root(fs) ? 1 : 0);
    int seen = 0, mask = 0;
    /* unlink the entries as we go: the cookie must stay valid and nothing may repeat or be skipped */
    while (tmpfs_readdir(d, &c, &e) == 1) {
        int i = e.name[1] - '0';
        CHECK((mask & (1 << i)) == 0);
        mask |= 1 << i;
        seen++;
        EQ(tmpfs_unlink(d, e.name), 0);
    }
    EQ(seen, 6);
    EQ(mask, 0x3f);
    EQ(tmpfs_readdir(d, &c, &e), 0);
    /* readdir on a file */
    mkfile(root, "plain");
    tmpfs_node *p = look(root, "plain");
    c = 0;
    EQ(tmpfs_readdir(p, &c, &e), -TMPFS_ENOTDIR);
    tmpfs_release(p);
    tmpfs_release(d);
    tmpfs_destroy_fs(fs);
}

static void t_space(void)
{
    tmpfs_fs *fs = newfs(3 * TMPFS_PAGE_SIZE);
    tmpfs_node *root = tmpfs_root(fs), *f;
    EQ(tmpfs_create(root, "big", 0644, &f), 0);
    static char buf[5 * TMPFS_PAGE_SIZE];
    memset(buf, 'q', sizeof buf);
    /* only 3 pages fit: partial write reports bytes actually stored */
    EQ(tmpfs_write(f, 0, buf, sizeof buf), 3 * TMPFS_PAGE_SIZE);
    EQ(tmpfs_write(f, 3 * TMPFS_PAGE_SIZE, buf, 10), -TMPFS_ENOSPC);
    tmpfs_statbuf st;
    tmpfs_stat(f, &st);
    EQ(st.size, 3 * TMPFS_PAGE_SIZE);
    /* overwriting existing pages needs no new space */
    EQ(tmpfs_write(f, 0, buf, TMPFS_PAGE_SIZE), TMPFS_PAGE_SIZE);
    /* freeing makes room again */
    EQ(tmpfs_truncate(f, TMPFS_PAGE_SIZE), 0);
    EQ(tmpfs_write(f, TMPFS_PAGE_SIZE, buf, TMPFS_PAGE_SIZE), TMPFS_PAGE_SIZE);
    tmpfs_release(f);
    EQ(tmpfs_unlink(root, "big"), 0);
    EQ(tmpfs_used_pages(fs), 0);
    tmpfs_destroy_fs(fs);
}

/* Randomized single-file test against a flat byte model. */
static void t_fallocate(void)
{
    const uint64_t P = TMPFS_PAGE_SIZE;
    tmpfs_fs *fs = newfs(6 * P);
    tmpfs_node *root = tmpfs_root(fs), *f, *d;
    tmpfs_statbuf st;
    EQ(tmpfs_create(root, "f", 0644, &f), 0);
    EQ(tmpfs_mkdir(root, "d", 0755, &d), 0);
    EQ(tmpfs_fallocate(d, 0, 0, P), -TMPFS_EISDIR);
    EQ(tmpfs_fallocate(f, 0, 0, 0), -TMPFS_EINVAL);
    EQ(tmpfs_fallocate(f, 0, 100, 2 * P), 0);                 /* pages 0..2 (offset 100 spills into a third) */
    tmpfs_stat(f, &st);
    EQ(st.size, 100 + 2 * P);
    EQ(tmpfs_used_pages(fs), 3);
    EQ(tmpfs_fallocate(f, 0, 0, P), 0);                       /* already allocated: no change */
    EQ(tmpfs_used_pages(fs), 3);
    EQ(tmpfs_fallocate(f, 1, 3 * P, P), 0);                   /* KEEP_SIZE */
    tmpfs_stat(f, &st);
    EQ(st.size, 100 + 2 * P);
    EQ(tmpfs_used_pages(fs), 4);
    /* data written into preallocated pages needs no space and survives */
    char b[4];
    EQ(tmpfs_write(f, 3 * P, "abc", 3), 3);
    EQ(tmpfs_used_pages(fs), 4);
    EQ(tmpfs_read(f, 3 * P, b, 3), 3);                        /* the write extended the size past the KEEP_SIZE area */
    EQ(memcmp(b, "abc", 3), 0);
    EQ(tmpfs_read(f, 150, b, 4), 4);
    EQ(b[0] == 0 && b[3] == 0, 1);
    /* all or nothing: 6-page limit, 4 used; 3 more pages do not fit */
    EQ(tmpfs_fallocate(f, 0, 4 * P, 3 * P), -TMPFS_ENOSPC);
    EQ(tmpfs_used_pages(fs), 4);
    tmpfs_stat(f, &st);
    EQ(st.size, 3 * P + 3);                                   /* unchanged by the failure */
    EQ(tmpfs_fallocate(f, 0, 4 * P, 2 * P), 0);               /* exactly the remaining 2 */
    EQ(tmpfs_used_pages(fs), 6);
    EQ(tmpfs_fallocate(f, 0, 6 * P, 1), -TMPFS_ENOSPC);
    EQ(tmpfs_fallocate(f, 0, 1ULL << 40, 1), -TMPFS_EFBIG);
    EQ(tmpfs_truncate(f, 0), 0);
    EQ(tmpfs_used_pages(fs), 0);
    /* an allocation failure after some pages were obtained leaves the file untouched */
    for (long k = 0; k < 6; k++) {
        host_fail_after = k;
        int r = tmpfs_fallocate(f, 0, 0, 4 * P);
        host_fail_after = -1;
        if (r == 0) {
            EQ(tmpfs_used_pages(fs), 4);
            EQ(tmpfs_truncate(f, 0), 0);
            EQ(tmpfs_used_pages(fs), 0);
            continue;
        }
        EQ(r, -TMPFS_ENOMEM);
        EQ(tmpfs_used_pages(fs), 0);
        tmpfs_stat(f, &st);
        EQ(st.size, 0);
    }
    tmpfs_release(f);
    tmpfs_release(d);
    EQ(tmpfs_unlink(root, "f"), 0);
    EQ(tmpfs_rmdir(root, "d"), 0);
    EQ(tmpfs_used_pages(fs), 0);
    tmpfs_destroy_fs(fs);
}

static void t_model(void)
{
    enum { MAX = 40000 };
    static unsigned char model[MAX], got[MAX];
    unsigned long long s = 88172645463325252ULL;
#define RND() (s ^= s << 13, s ^= s >> 7, s ^= s << 17, s)
    tmpfs_fs *fs = newfs(0);
    tmpfs_node *f;
    EQ(tmpfs_create(tmpfs_root(fs), "m", 0644, &f), 0);
    size_t size = 0;
    int bad = 0;
    for (int it = 0; it < 4000; it++) {
        unsigned op = RND() % 10;
        if (op < 6) {
            size_t off = RND() % (MAX - 1), len = 1 + RND() % 6000;
            if (off + len > MAX) len = MAX - off;
            unsigned char data[6000];
            for (size_t i = 0; i < len; i++) data[i] = (unsigned char)RND();
            if (tmpfs_write(f, off, data, len) != (int64_t)len) bad++;
            if (off > size) memset(model + size, 0, off - size);
            memcpy(model + off, data, len);
            if (off + len > size) size = off + len;
        } else if (op < 8) {
            size_t ns = RND() % MAX;
            if (tmpfs_truncate(f, ns) != 0) bad++;
            if (ns > size) memset(model + size, 0, ns - size);
            size = ns;
        } else {
            size_t off = RND() % MAX, len = 1 + RND() % 8000;
            int64_t r = tmpfs_read(f, off, got, len);
            size_t want = off >= size ? 0 : (len < size - off ? len : size - off);
            if (r != (int64_t)want || memcmp(got, model + off, want) != 0) bad++;
        }
    }
    EQ(bad, 0);
    EQ(tmpfs_read(f, 0, got, MAX), (int64_t)size);
    CHECK(memcmp(got, model, size) == 0);
    tmpfs_release(f);
    tmpfs_destroy_fs(fs);
}

/* Scenario used for allocation-failure injection. Must never crash or leak. */
static void oom_scenario(void)
{
    tmpfs_fs *fs;
    if (tmpfs_create_fs(0, &fs) != 0) return;
    tmpfs_node *root = tmpfs_root(fs), *a = NULL, *f = NULL, *s = NULL;
    tmpfs_mkdir(root, "a", 0755, &a);
    if (a) {
        tmpfs_create(a, "f", 0644, &f);
        if (f) {
            char buf[9000] = {1};
            tmpfs_write(f, 0, buf, sizeof buf);
            tmpfs_write(f, 100000, buf, 10);
            tmpfs_truncate(f, 10);
            tmpfs_release(f);
        }
        tmpfs_symlink(a, "s", "target", &s);
        if (s) tmpfs_release(s);
        tmpfs_rename(a, "f", root, "moved");
        tmpfs_rename(root, "moved", a, "s");
        tmpfs_node *h = NULL;
        if (tmpfs_lookup(a, "s", &h) == 0) {
            tmpfs_link(root, "hard", h);
            tmpfs_release(h);
        }
        tmpfs_unlink(root, "hard");
        tmpfs_release(a);
    }
    tmpfs_rmdir(root, "a");
    tmpfs_destroy_fs(fs);
}

static void t_oom(void)
{
    long n = 0;
    for (long k = 0; k < 200; k++) {
        host_fail_after = k;
        oom_scenario();
        host_fail_after = -1;
        if (host_outstanding != 0) {
            n++;
            host_outstanding = 0;
        }
    }
    EQ(n, 0); /* number of failure points that leaked */
}

int main(void)
{
    struct { const char *name; void (*fn)(void); } tests[] = {
        { "read/write/sparse", t_rw }, { "truncate", t_truncate }, { "directories", t_dirs },
        { "timestamps", t_times }, { "mknod", t_mknod }, { "names", t_names }, { "links+symlinks", t_links }, { "unlink while open", t_unlink_open },
        { "rename", t_rename }, { "readdir cookies", t_readdir }, { "space limit", t_space }, { "fallocate", t_fallocate },
        { "random model", t_model }, { "oom injection", t_oom },
    };
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-22s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
        if (host_outstanding != 0) {
            printf("  LEAK: %ld allocations outstanding\n", host_outstanding);
            failures++;
            host_outstanding = 0;
        }
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
