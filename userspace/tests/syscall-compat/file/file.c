/* SPDX-License-Identifier: MIT */
/* T014 file and VFS syscall tests. One group, one static executable, built on axt.h.
 * Covers the AX_LINUX_SYSCALLS subset entries for open/openat/creat/close, read/write family,
 * lseek, dup family, pipe/pipe2, fcntl, ioctl (error cases), stat family, access, getcwd/chdir,
 * mkdir/rmdir/unlink/rename/link/symlink/readlink, getdents64, ftruncate, fsync.
 * Every test removes what it creates inside axt_dir. */
#include "axt.h"
#include "axt_linux.h"

#define BADPTR ((long)1)        /* unmapped user address: must give -EFAULT, never a crash */

static long path_open(const char *name, long flags, long mode) {
    char p[300];
    if (axt_path(p, sizeof p, name)) return -AX_ENAMETOOLONG;
    return axt_syscall3(AX_SYS_open, (long)p, flags, mode);
}
static long mk(const char *name, const char *data) {  /* create file with data; returns 0 or -errno */
    long fd = path_open(name, AX_O_CREAT | AX_O_WRONLY | AX_O_TRUNC, 0600);
    if (fd < 0) return fd;
    long n = (long)axt_strlen(data);
    long w = n ? axt_syscall3(AX_SYS_write, fd, (long)data, n) : 0;
    axt_syscall1(AX_SYS_close, fd);
    return w == n ? 0 : (w < 0 ? w : -AX_EIO);
}
static long rm(const char *name) {
    char p[300];
    if (axt_path(p, sizeof p, name)) return -AX_ENAMETOOLONG;
    return axt_syscall1(AX_SYS_unlink, (long)p);
}
static long rd(const char *name) {
    char p[300];
    if (axt_path(p, sizeof p, name)) return -AX_ENAMETOOLONG;
    return axt_syscall1(AX_SYS_rmdir, (long)p);
}
/* Safe path helper: buffer is initialised and an axt_path failure (-DAXT_NO_SCRATCH, name too long) fails the
 * test and returns instead of passing garbage to the kernel. Use only inside a test body. */
#define P(var, name) char var[300] = { 0 }; AXT_ASSERT_EQ(axt_path(var, sizeof var, name), 0)

/* ---- open / creat / close ---- */
// AXT-TEST: open_creat_close_basic
// AXT-COVERS: close,open,unlink
// AXT-ERRNO: close=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_creat_close_basic) {
    AXT_NEEDS_SCRATCH();
    P(f, "a");
    long fd = axt_syscall3(AX_SYS_open, (long)f, AX_O_CREAT | AX_O_RDWR, 0600);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_close, fd), 0);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, fd), -AX_EBADF);
    AXT_EXPECT_EQ(rm("a"), 0);
}
// AXT-TEST: open_enoent
// AXT-COVERS: open
// AXT-ERRNO: open=ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_enoent) {
    AXT_NEEDS_SCRATCH();
    P(f, "missing");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)f, AX_O_RDONLY, 0), -AX_ENOENT);
}
// AXT-TEST: open_excl_eexist
// AXT-COVERS: close,open,unlink,write
// AXT-ERRNO: open=EEXIST
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_excl_eexist) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(f, "a");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)f, AX_O_CREAT | AX_O_EXCL | AX_O_WRONLY, 0600), -AX_EEXIST);
    rm("a");
}
// AXT-TEST: open_enotdir_component
// AXT-COVERS: close,open,unlink,write
// AXT-ERRNO: open=ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_enotdir_component) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(f, "a/b");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)f, AX_O_RDONLY, 0), -AX_ENOTDIR);
    rm("a");
}
// AXT-TEST: open_directory_flag_on_file_enotdir
// AXT-COVERS: close,open,unlink,write
// AXT-ERRNO: open=ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_directory_flag_on_file_enotdir) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(f, "a");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)f, AX_O_RDONLY | AX_O_DIRECTORY, 0), -AX_ENOTDIR);
    rm("a");
}
// AXT-TEST: open_dir_for_write_eisdir
// AXT-COVERS: open
// AXT-ERRNO: open=EISDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_dir_for_write_eisdir) {
    AXT_NEEDS_SCRATCH();
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_WRONLY, 0), -AX_EISDIR);
}
// AXT-TEST: open_efault
// AXT-COVERS: open
// AXT-ERRNO: open=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_efault) {
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, BADPTR, AX_O_RDONLY, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, 0, AX_O_RDONLY, 0), -AX_EFAULT);
}
// AXT-TEST: open_trunc_and_append
// AXT-COVERS: close,open,stat,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(open_trunc_and_append) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "hello"), 0);
    long fd = path_open("a", AX_O_WRONLY | AX_O_APPEND, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_write, fd, (long)"!!", 2), 2);
    axt_syscall1(AX_SYS_close, fd);
    P(f, "a");
    struct ax_stat st;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)f, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 7);
    fd = path_open("a", AX_O_WRONLY | AX_O_TRUNC, 0);
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_close, fd);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)f, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 0);
    rm("a");
}
// AXT-TEST: creat_basic_and_trunc
// AXT-COVERS: close,creat,open,stat,unlink,write
// AXT-ERRNO: creat=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(creat_basic_and_trunc) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "xyz"), 0);
    P(f, "a");
    long fd = axt_syscall2(AX_SYS_creat, (long)f, 0600);
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_close, fd);
    struct ax_stat st;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)f, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_creat, BADPTR, 0600), -AX_EFAULT);
    rm("a");
}
// AXT-TEST: openat_dirfd_and_fdcwd
// AXT-COVERS: close,open,openat,unlink
// AXT-ERRNO: openat=EBADF,EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(openat_dirfd_and_fdcwd) {
    AXT_NEEDS_SCRATCH();
    long d = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(d, 0);
    long fd = axt_syscall4(AX_SYS_openat, d, (long)"rel", AX_O_CREAT | AX_O_WRONLY, 0600);
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_close, fd);
    AXT_EXPECT_EQ(rm("rel"), 0);
    P(abs, "abs");
    fd = axt_syscall4(AX_SYS_openat, -9999, (long)abs, AX_O_CREAT | AX_O_WRONLY, 0600);  /* absolute path ignores dirfd */
    AXT_EXPECT_GE(fd, 0);
    if (fd >= 0) axt_syscall1(AX_SYS_close, fd);
    rm("abs");
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_openat, -1, (long)"rel", AX_O_RDONLY, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_openat, d, BADPTR, AX_O_RDONLY, 0), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, d);
}
// AXT-TEST: openat_dirfd_not_dir_enotdir
// AXT-COVERS: close,open,openat,unlink,write
// AXT-ERRNO: openat=ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(openat_dirfd_not_dir_enotdir) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_openat, fd, (long)"x", AX_O_RDONLY, 0), -AX_ENOTDIR);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: close_badfd
// AXT-COVERS: close
// AXT-ERRNO: close=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(close_badfd) {
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, -1), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, 100000), -AX_EBADF);
}

/* ---- read / write / pread / pwrite / readv / writev ---- */
// AXT-TEST: read_write_roundtrip
// AXT-COVERS: close,lseek,open,read,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(read_write_roundtrip) {
    AXT_NEEDS_SCRATCH();
    long fd = path_open("a", AX_O_CREAT | AX_O_RDWR, 0600);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_write, fd, (long)"abcdef", 6), 6);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 0, AX_SEEK_SET), 0);
    char b[8] = {0};
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)b, 8), 6);
    AXT_EXPECT_EQ(axt_strcmp(b, "abcdef"), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)b, 8), 0);   /* EOF */
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)b, 0), 0);   /* zero length */
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: read_write_errors
// AXT-COVERS: close,open,read,unlink,write
// AXT-ERRNO: read=EBADF,EFAULT; write=EBADF,EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(read_write_errors) {
    AXT_NEEDS_SCRATCH();
    char b[4];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, -1, (long)b, 4), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_write, -1, (long)b, 4), -AX_EBADF);
    AXT_ASSERT_EQ(mk("a", "xx"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_write, fd, (long)"q", 1), -AX_EBADF);   /* read-only fd */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, fd, BADPTR, 4), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, fd);
    fd = path_open("a", AX_O_WRONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, fd, (long)b, 4), -AX_EBADF);      /* write-only fd */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_write, fd, BADPTR, 4), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: read_directory_eisdir
// AXT-COVERS: close,open,read
// AXT-ERRNO: read=EISDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(read_directory_eisdir) {
    AXT_NEEDS_SCRATCH();
    long fd = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(fd, 0);
    char b[8];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, fd, (long)b, 8), -AX_EISDIR);
    axt_syscall1(AX_SYS_close, fd);
}
// AXT-TEST: pread_pwrite
// AXT-COVERS: close,lseek,open,pread64,pwrite64,unlink
// AXT-ERRNO: pread64=EBADF,EFAULT,EINVAL; pwrite64=EBADF,EFAULT,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pread_pwrite) {
    AXT_NEEDS_SCRATCH();
    long fd = path_open("a", AX_O_CREAT | AX_O_RDWR, 0600);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pwrite64, fd, (long)"abcd", 4, 2), 4);
    char b[8] = {0};
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)b, 8, 2), 4);
    AXT_EXPECT_EQ(axt_strcmp(b, "abcd"), 0);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)b, 2, 0), 2);   /* hole reads zeros */
    AXT_EXPECT_TRUE(b[0] == 0 && b[1] == 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 0, AX_SEEK_CUR), 0);      /* pread/pwrite leave offset alone */
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pread64, fd, (long)b, 2, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pwrite64, fd, (long)b, 2, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pread64, fd, BADPTR, 2, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pwrite64, fd, BADPTR, 2, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pread64, -1, (long)b, 2, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pwrite64, -1, (long)b, 2, 0), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: pread_pipe_espipe
// AXT-COVERS: close,pipe,pread64,pwrite64
// AXT-ERRNO: pread64=ESPIPE; pwrite64=ESPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pread_pipe_espipe) {
    int p[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)p), 0);
    char b[2];
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pread64, p[0], (long)b, 1, 0), -AX_ESPIPE);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_pwrite64, p[1], (long)b, 1, 0), -AX_ESPIPE);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: readv_writev
// AXT-COVERS: close,lseek,open,readv,unlink,writev
// AXT-ERRNO: readv=EBADF,EFAULT; writev=EBADF,EFAULT,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(readv_writev) {
    AXT_NEEDS_SCRATCH();
    long fd = path_open("a", AX_O_CREAT | AX_O_RDWR, 0600);
    AXT_ASSERT_GE(fd, 0);
    struct ax_iovec w[3] = { { "ab", 2 }, { "", 0 }, { "cde", 3 } };
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_writev, fd, (long)w, 3), 5);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 0, AX_SEEK_SET), 0);
    char x[2] = {0}, y[8] = {0};
    struct ax_iovec r[2] = { { x, 2 }, { y, 8 } };
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_readv, fd, (long)r, 2), 5);
    AXT_EXPECT_TRUE(x[0] == 'a' && x[1] == 'b' && y[0] == 'c' && y[2] == 'e');
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_writev, fd, (long)w, 0), 0);    /* zero iovecs */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readv, -1, (long)r, 2), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, -1, (long)w, 3), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, fd, BADPTR, 2), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readv, fd, BADPTR, 2), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, fd, (long)w, -1), -AX_EINVAL);   /* iovcnt < 0 */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, fd, (long)w, 1025), -AX_EINVAL); /* iovcnt > IOV_MAX */
    struct ax_iovec bad[1] = { { (void *)BADPTR, 4 } };
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, fd, (long)bad, 1), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: writev_total_overflow_DEVIATION
// AXT-COVERS: close,open,unlink,writev
// AXT-ERRNO: writev=EFAULT
// AXT-EVIDENCE: DEVIATION (no host oracle, see comment)
AXT_TEST(writev_total_overflow_DEVIATION) {
    AXT_NEEDS_SCRATCH();
    /* DEVIATION (docs/SYSCALL-ABI.md, ruled by L05): total length over INT64_MAX returns
     * -AX_EFAULT in Axiovarn; Linux returns -EINVAL. This test checks the Axiovarn expectation.
     * Host Linux clamps each iov_len to MAX_RW_COUNT instead of summing, so on the host this
     * call returns -EFAULT only because buf is not that large: it is NOT an oracle for the
     * deviation and gets no HOST-ORACLE label. It only becomes meaningful against Axiovarn. */
    long fd = path_open("a", AX_O_CREAT | AX_O_WRONLY, 0600);
    AXT_ASSERT_GE(fd, 0);
    static char buf[16];
    struct ax_iovec v[2] = { { buf, 0x7fffffffffffffffUL }, { buf, 16 } };
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_writev, fd, (long)v, 2), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}

/* ---- lseek ---- */
// AXT-TEST: lseek_whences_and_errors
// AXT-COVERS: close,lseek,open,unlink,write
// AXT-ERRNO: lseek=EBADF,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(lseek_whences_and_errors) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "0123456789"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 3, AX_SEEK_SET), 3);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 2, AX_SEEK_CUR), 5);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, -1, AX_SEEK_END), 9);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, fd, 5, AX_SEEK_END), 15);          /* past EOF ok */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, fd, -1, AX_SEEK_SET), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, fd, 0, 99), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, -1, 0, AX_SEEK_SET), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: lseek_pipe_espipe
// AXT-COVERS: close,lseek,pipe
// AXT-ERRNO: lseek=ESPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(lseek_pipe_espipe) {
    int p[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)p), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, p[0], 0, AX_SEEK_SET), -AX_ESPIPE);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}

/* ---- dup / dup2 / dup3 ---- */
// AXT-TEST: dup_shares_offset
// AXT-COVERS: close,dup,lseek,open,read,unlink,write
// AXT-ERRNO: dup=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dup_shares_offset) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "abcdef"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    long d = axt_syscall1(AX_SYS_dup, fd);
    AXT_ASSERT_GE(d, 0);
    AXT_EXPECT_NE(d, fd);
    char b[4];
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)b, 2), 2);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, d, 0, AX_SEEK_CUR), 2);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_dup, -1), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd); axt_syscall1(AX_SYS_close, d);
    rm("a");
}
// AXT-TEST: dup2_semantics
// AXT-COVERS: close,dup2,open,unlink,write
// AXT-ERRNO: dup2=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dup2_semantics) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "abcdef"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    long target = fd + 10;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_dup2, fd, target), target);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_dup2, fd, fd), fd);               /* same fd: no-op, returns fd */
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_dup2, -1, target), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_dup2, -1, -1), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_dup2, fd, -1), -AX_EBADF);
    axt_syscall1(AX_SYS_close, target); axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: dup3_semantics
// AXT-COVERS: close,dup3,fcntl,open,unlink,write
// AXT-ERRNO: dup3=EBADF,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dup3_semantics) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "x"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    long target = fd + 10;
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_dup3, fd, target, AX_O_CLOEXEC), target);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, target, AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_dup3, fd, fd, 0), -AX_EINVAL);         /* oldfd == newfd */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_dup3, fd, target, 0x1), -AX_EINVAL);   /* bad flag */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_dup3, -1, target, 0), -AX_EBADF);
    axt_syscall1(AX_SYS_close, target); axt_syscall1(AX_SYS_close, fd);
    rm("a");
}

/* ---- pipe / pipe2 ---- */
// AXT-TEST: pipe_roundtrip_and_eof
// AXT-COVERS: close,pipe,read,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pipe_roundtrip_and_eof) {
    int p[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)p), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_write, p[1], (long)"hi", 2), 2);
    char b[4] = {0};
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, p[0], (long)b, 4), 2);
    AXT_EXPECT_TRUE(b[0] == 'h' && b[1] == 'i');
    axt_syscall1(AX_SYS_close, p[1]);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, p[0], (long)b, 4), 0);              /* writer closed: EOF */
    axt_syscall1(AX_SYS_close, p[0]);
}
// AXT-TEST: pipe_wrong_direction_ebadf
// AXT-COVERS: close,pipe,read,write
// AXT-ERRNO: read=EBADF; write=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pipe_wrong_direction_ebadf) {
    int p[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)p), 0);
    char b[2];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_write, p[0], (long)b, 1), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, p[1], (long)b, 1), -AX_EBADF);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: pipe_efault
// AXT-COVERS: pipe,pipe2
// AXT-ERRNO: pipe=EFAULT; pipe2=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pipe_efault) {
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_pipe, BADPTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_pipe2, BADPTR, 0), -AX_EFAULT);
}
// AXT-TEST: pipe2_flags
// AXT-COVERS: close,fcntl,pipe2,read
// AXT-ERRNO: pipe2=EINVAL; read=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(pipe2_flags) {
    int p[2];
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_pipe2, (long)p, AX_O_CLOEXEC | AX_O_NONBLOCK), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, p[0], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_TRUE((axt_syscall3(AX_SYS_fcntl, p[0], AX_F_GETFL, 0) & AX_O_NONBLOCK) != 0);
    char b[2];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_read, p[0], (long)b, 1), -AX_EAGAIN);  /* empty, nonblocking */
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_pipe2, (long)p, 0x40000000), -AX_EINVAL);  /* unknown flag */
}

/* ---- fcntl ---- */
// AXT-TEST: fcntl_getfd_setfd
// AXT-COVERS: close,fcntl,open,unlink,write
// AXT-ERRNO: fcntl=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(fcntl_getfd_setfd) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFD, 0), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_SETFD, AX_FD_CLOEXEC), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_SETFD, 0), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFD, 0), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, -1, AX_F_GETFD, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, -1, AX_F_SETFD, 0), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: fcntl_getfl_setfl
// AXT-COVERS: close,fcntl,open,unlink,write
// AXT-ERRNO: fcntl=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(fcntl_getfl_setfl) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDWR, 0);
    AXT_ASSERT_GE(fd, 0);
    long fl = axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFL, 0);
    AXT_EXPECT_EQ(fl & 3, AX_O_RDWR);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_SETFL, fl | AX_O_NONBLOCK), 0);
    AXT_EXPECT_TRUE((axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFL, 0) & AX_O_NONBLOCK) != 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_SETFL, fl | AX_O_APPEND), 0);
    AXT_EXPECT_TRUE((axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFL, 0) & AX_O_APPEND) != 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, fd, AX_F_GETFL, 0) & 3, AX_O_RDWR);  /* access mode unchanged */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, -1, AX_F_GETFL, 0), -AX_EBADF);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: fcntl_dupfd
// AXT-COVERS: close,fcntl,open,unlink,write
// AXT-ERRNO: fcntl=EBADF,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(fcntl_dupfd) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    long d = axt_syscall3(AX_SYS_fcntl, fd, AX_F_DUPFD, fd + 20);
    AXT_EXPECT_GE(d, fd + 20);                                                  /* lowest free >= arg */
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_fcntl, d, AX_F_GETFD, 0), 0);                /* AX_F_DUPFD clears CLOEXEC */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, -1, AX_F_DUPFD, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, fd, AX_F_DUPFD, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, fd, AX_F_DUPFD, 0x7fffffff), -AX_EINVAL); /* >= RLIMIT_NOFILE */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_fcntl, fd, 0x7fff, 0), -AX_EINVAL);    /* unknown cmd */
    axt_syscall1(AX_SYS_close, d); axt_syscall1(AX_SYS_close, fd);
    rm("a");
}

/* ---- ioctl error cases ---- */
// AXT-TEST: ioctl_tty_on_nontty_enotty
// AXT-COVERS: close,ioctl,open,pipe,unlink,write
// AXT-ERRNO: ioctl=ENOTTY
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(ioctl_tty_on_nontty_enotty) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    struct ax_termios t; struct ax_winsize ws;
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, fd, AX_TCGETS, (long)&t), -AX_ENOTTY);
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, fd, AX_TIOCGWINSZ, (long)&ws), -AX_ENOTTY);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
    int p[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)p), 0);
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, p[0], AX_TCGETS, (long)&t), -AX_ENOTTY);
    axt_syscall1(AX_SYS_close, p[0]); axt_syscall1(AX_SYS_close, p[1]);
}
// AXT-TEST: ioctl_badfd
// AXT-COVERS: ioctl
// AXT-ERRNO: ioctl=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(ioctl_badfd) {
    struct ax_termios t; struct ax_winsize ws;
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, -1, AX_TCGETS, (long)&t), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, -1, AX_TIOCGWINSZ, (long)&ws), -AX_EBADF);
}
// AXT-TEST: ioctl_tty_efault_if_tty
// AXT-COVERS: ioctl
// AXT-ERRNO: ioctl=EFAULT
// AXT-EVIDENCE: none yet (SKIPPED on host without a tty; needs a tty fd, e.g. QEMU serial)
AXT_TEST(ioctl_tty_efault_if_tty) {
    /* Only meaningful when fd 0/1/2 is a tty (e.g. serial console in QEMU). Skipped otherwise. */
    struct ax_termios t;
    long fd = -1;
    for (long i = 0; i < 3; i++)
        if (axt_syscall3(AX_SYS_ioctl, i, AX_TCGETS, (long)&t) == 0) { fd = i; break; }
    if (fd < 0) AXT_SKIP("no tty on fd 0..2");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, fd, AX_TCGETS, BADPTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_ioctl, fd, AX_TIOCGWINSZ, BADPTR), -AX_EFAULT);
}

/* ---- stat family ---- */
// AXT-TEST: stat_layout_and_fields
// AXT-COVERS: close,fstat,open,stat,umask,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stat_layout_and_fields) {
    AXT_NEEDS_SCRATCH();
    _Static_assert(sizeof(struct ax_stat) == 144, "struct ax_stat is 144 bytes");
    long old_umask = axt_syscall1(AX_SYS_umask, 0);            /* mode check must not depend on the caller's umask */
    AXT_ASSERT_EQ(mk("a", "12345"), 0);
    P(f, "a");
    struct ax_stat st;
    memset(&st, 0xAA, sizeof st);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_stat, (long)f, (long)&st), 0);
    AXT_EXPECT_TRUE(AX_S_ISREG(st.st_mode));
    AXT_EXPECT_EQ(st.st_mode & 07777, 0600);
    AXT_EXPECT_EQ(st.st_size, 5);
    AXT_EXPECT_EQ(st.st_nlink, 1);
    AXT_EXPECT_TRUE(st.st_blksize > 0);
    AXT_EXPECT_TRUE(st.st_ino != 0);
    /* The kernel must overwrite the whole 144 bytes: padding and unused words are zero (Linux zeroes them). */
    AXT_EXPECT_EQ(st.__pad0, 0);
    AXT_EXPECT_EQ(st.__unused[0] | st.__unused[1] | st.__unused[2], 0);
    AXT_EXPECT_EQ(st.st_rdev, 0);                              /* regular file */
    /* Timestamps of a file created just now: set, nanoseconds in range, sec positive (no timing comparison). */
    AXT_EXPECT_TRUE((int64_t)st.st_mtime_sec > 0 && st.st_mtime_nsec < 1000000000UL);
    AXT_EXPECT_TRUE((int64_t)st.st_ctime_sec > 0 && st.st_ctime_nsec < 1000000000UL);
    AXT_EXPECT_TRUE((int64_t)st.st_atime_sec > 0 && st.st_atime_nsec < 1000000000UL);
    struct ax_stat fs;
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_fstat, fd, (long)&fs), 0);
    AXT_EXPECT_EQ(fs.st_ino, st.st_ino);
    AXT_EXPECT_EQ(fs.st_dev, st.st_dev);
    AXT_EXPECT_EQ(fs.st_size, 5);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
    axt_syscall1(AX_SYS_umask, old_umask);
}
// AXT-TEST: stat_dir
// AXT-COVERS: stat
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stat_dir) {
    AXT_NEEDS_SCRATCH();
    struct ax_stat st;
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_stat, (long)axt_dir, (long)&st), 0);
    AXT_EXPECT_TRUE(AX_S_ISDIR(st.st_mode));
}
// AXT-TEST: stat_errors
// AXT-COVERS: close,fstat,lstat,open,stat,unlink,write
// AXT-ERRNO: fstat=EBADF,EFAULT; lstat=EFAULT,ENOENT; stat=EFAULT,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stat_errors) {
    AXT_NEEDS_SCRATCH();
    struct ax_stat st;
    P(missing, "missing");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)missing, (long)&st), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_lstat, (long)missing, (long)&st), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, BADPTR, (long)&st), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)axt_dir, BADPTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_lstat, (long)axt_dir, BADPTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_fstat, -1, (long)&st), -AX_EBADF);
    long dfd = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);   /* own fd: does not rely on fd 0 */
    AXT_ASSERT_GE(dfd, 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_fstat, dfd, BADPTR), -AX_EFAULT);
    axt_syscall1(AX_SYS_close, dfd);
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(bad, "a/b");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)bad, (long)&st), -AX_ENOTDIR);
    rm("a");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)"", (long)&st), -AX_ENOENT);
}
// AXT-TEST: lstat_vs_stat_symlink
// AXT-COVERS: close,lstat,open,stat,symlink,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(lstat_vs_stat_symlink) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("t", "xyz"), 0);
    P(l, "l"); P(t, "t");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"t", (long)l), 0);
    struct ax_stat s1, s2;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_lstat, (long)l, (long)&s1), 0);
    AXT_EXPECT_TRUE(AX_S_ISLNK(s1.st_mode));
    AXT_EXPECT_EQ(s1.st_size, 1);                                    /* length of the target string "t" */
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)l, (long)&s2), 0);
    AXT_EXPECT_TRUE(AX_S_ISREG(s2.st_mode));
    AXT_EXPECT_EQ(s2.st_size, 3);
    rm("l"); rm("t");
}
// AXT-TEST: newfstatat_variants
// AXT-COVERS: close,newfstatat,open,symlink,unlink,write
// AXT-ERRNO: newfstatat=EBADF,EFAULT,EINVAL,ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(newfstatat_variants) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("t", "xyz"), 0);
    P(l, "l");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"t", (long)l), 0);
    long d = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(d, 0);
    struct ax_stat st;
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_newfstatat, d, (long)"t", (long)&st, 0), 0);
    AXT_EXPECT_EQ(st.st_size, 3);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_newfstatat, d, (long)"l", (long)&st, AX_AT_SYMLINK_NOFOLLOW), 0);
    AXT_EXPECT_TRUE(AX_S_ISLNK(st.st_mode));
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_newfstatat, AX_AT_FDCWD, (long)axt_dir, (long)&st, 0), 0);
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_newfstatat, d, (long)"", (long)&st, AX_AT_EMPTY_PATH), 0);  /* AT_EMPTY_PATH: dir itself */
    AXT_EXPECT_TRUE(AX_S_ISDIR(st.st_mode));
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_newfstatat, d, (long)"nope", (long)&st, 0), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_newfstatat, -1, (long)"t", (long)&st, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_newfstatat, d, BADPTR, (long)&st, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_newfstatat, d, (long)"t", BADPTR, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall4(AX_SYS_newfstatat, d, (long)"t", (long)&st, 0x40000000), -AX_EINVAL);
    axt_syscall1(AX_SYS_close, d);
    rm("l"); rm("t");
}

/* ---- access ---- */
// AXT-TEST: access_checks
// AXT-COVERS: access,close,open,unlink,write
// AXT-ERRNO: access=EFAULT,EINVAL,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(access_checks) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(f, "a"); P(m, "missing");
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_access, (long)f, AX_F_OK), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_access, (long)f, AX_R_OK | AX_W_OK), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_access, (long)m, AX_F_OK), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_access, BADPTR, AX_F_OK), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_access, (long)f, 0x40), -AX_EINVAL);
    P(bad, "a/b");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_access, (long)bad, AX_F_OK), -AX_ENOTDIR);
    rm("a");
}

/* ---- getcwd / chdir ---- */
// AXT-TEST: getcwd_chdir
// AXT-COVERS: chdir,close,getcwd,open,stat,unlink,write
// AXT-ERRNO: getcwd=EFAULT,ERANGE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getcwd_chdir) {
    AXT_NEEDS_SCRATCH();
    char old[400], now[400];
    long n = axt_syscall2(AX_SYS_getcwd, (long)old, sizeof old);
    AXT_ASSERT_GE(n, 2);                                       /* at least "/" plus NUL */
    AXT_EXPECT_EQ(old[0], '/');
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_chdir, (long)axt_dir), 0);
    n = axt_syscall2(AX_SYS_getcwd, (long)now, sizeof now);
    AXT_EXPECT_GE(n, 2);
    AXT_EXPECT_EQ(axt_strlen(now) + 1, n);                     /* returns length including NUL */
    {   /* compare identity, not the string: the scratch path may pass through a symlink */
        struct ax_stat a, b;
        AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)".", (long)&a), 0);
        AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)axt_dir, (long)&b), 0);
        AXT_EXPECT_TRUE(a.st_dev == b.st_dev && a.st_ino == b.st_ino);
        AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)now, (long)&b), 0);   /* getcwd's string must name the same dir */
        AXT_EXPECT_TRUE(a.st_dev == b.st_dev && a.st_ino == b.st_ino);
    }
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getcwd, (long)now, 1), -AX_ERANGE);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getcwd, BADPTR, 100), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_getcwd, (long)now, 0), -AX_ERANGE);
    AXT_EXPECT_EQ(mk("rel", "1"), 0);                          /* relative path resolves against new cwd */
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)"rel"), 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_chdir, (long)old), 0);   /* restore before runner rmdir */
}
// AXT-TEST: chdir_errors
// AXT-COVERS: chdir,close,open,unlink,write
// AXT-ERRNO: chdir=EFAULT,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(chdir_errors) {
    AXT_NEEDS_SCRATCH();
    P(m, "missing");
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_chdir, (long)m), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_chdir, BADPTR), -AX_EFAULT);
    AXT_ASSERT_EQ(mk("a", ""), 0);
    P(f, "a");
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_chdir, (long)f), -AX_ENOTDIR);
    rm("a");
}

/* ---- mkdir / rmdir / unlink ---- */
// AXT-TEST: mkdir_rmdir_basic
// AXT-COVERS: mkdir,rmdir,stat
// AXT-ERRNO: stat=ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mkdir_rmdir_basic) {
    AXT_NEEDS_SCRATCH();
    P(d, "d");
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    struct ax_stat st;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)d, (long)&st), 0);
    AXT_EXPECT_TRUE(AX_S_ISDIR(st.st_mode));
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_rmdir, (long)d), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)d, (long)&st), -AX_ENOENT);
}
// AXT-TEST: mkdir_errors
// AXT-COVERS: close,mkdir,open,rmdir,unlink,write
// AXT-ERRNO: mkdir=EEXIST,EFAULT,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mkdir_errors) {
    AXT_NEEDS_SCRATCH();
    P(d, "d"); P(deep, "x/y");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), -AX_EEXIST);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_mkdir, (long)deep, 0700), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_mkdir, BADPTR, 0700), -AX_EFAULT);
    AXT_ASSERT_EQ(mk("f", ""), 0);
    P(under, "f/z");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_mkdir, (long)under, 0700), -AX_ENOTDIR);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_mkdir, (long)"", 0700), -AX_ENOENT);
    rm("f"); rd("d");
}
// AXT-TEST: rmdir_errors
// AXT-COVERS: close,mkdir,open,rmdir,unlink,write
// AXT-ERRNO: rmdir=EFAULT,ENOENT,ENOTDIR,ENOTEMPTY
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rmdir_errors) {
    AXT_NEEDS_SCRATCH();
    P(d, "d"); P(f, "f"); P(m, "m");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    AXT_ASSERT_EQ(mk("d/inner", ""), 0);
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_rmdir, (long)d), -AX_ENOTEMPTY);
    rm("d/inner"); rd("d");
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_rmdir, (long)m), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_rmdir, BADPTR), -AX_EFAULT);
    AXT_ASSERT_EQ(mk("f", ""), 0);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_rmdir, (long)f), -AX_ENOTDIR);
    rm("f");
}
// AXT-TEST: unlink_errors
// AXT-COVERS: close,mkdir,open,rmdir,unlink,write
// AXT-ERRNO: unlink=EFAULT,EISDIR,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(unlink_errors) {
    AXT_NEEDS_SCRATCH();
    P(d, "d"); P(m, "m");
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_unlink, (long)m), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_unlink, BADPTR), -AX_EFAULT);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_unlink, (long)d), -AX_EISDIR);
    rd("d");
    AXT_ASSERT_EQ(mk("f", ""), 0);
    P(bad, "f/x");
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_unlink, (long)bad), -AX_ENOTDIR);
    rm("f");
}
// AXT-TEST: unlink_open_file_keeps_data
// AXT-COVERS: close,open,read,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(unlink_open_file_keeps_data) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "keep"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(rm("a"), 0);
    char b[8] = {0};
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)b, 8), 4);
    axt_syscall1(AX_SYS_close, fd);
}

/* ---- rename / link / symlink / readlink ---- */
// AXT-TEST: rename_basic_and_replace
// AXT-COVERS: close,open,rename,stat,unlink,write
// AXT-ERRNO: stat=ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rename_basic_and_replace) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "AAA"), 0);
    AXT_ASSERT_EQ(mk("b", "B"), 0);
    P(a, "a"); P(b, "b"); P(c, "c");
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_rename, (long)a, (long)c), 0);
    struct ax_stat st;
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_stat, (long)a, (long)&st), -AX_ENOENT);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_rename, (long)c, (long)b), 0);   /* replaces existing file */
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)b, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 3);
    rm("b");
}
// AXT-TEST: rename_errors
// AXT-COVERS: close,mkdir,open,rename,rmdir,unlink,write
// AXT-ERRNO: rename=EFAULT,EISDIR,ENOENT,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rename_errors) {
    AXT_NEEDS_SCRATCH();
    P(a, "a"); P(m, "m"); P(d, "d");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, (long)m, (long)a), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, BADPTR, (long)a), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, (long)a, BADPTR), -AX_EFAULT);
    AXT_ASSERT_EQ(mk("a", ""), 0);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, (long)a, (long)d), -AX_EISDIR);     /* file over dir */
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, (long)d, (long)a), -AX_ENOTDIR);    /* dir over file */
    P(bad, "a/x");
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_rename, (long)a, (long)bad), -AX_ENOTDIR);
    rm("a"); rd("d");
}
// AXT-TEST: link_basic_and_errors
// AXT-COVERS: close,link,mkdir,open,rmdir,stat,unlink,write
// AXT-ERRNO: link=EEXIST,EFAULT,ENOENT,EPERM
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(link_basic_and_errors) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "data"), 0);
    P(a, "a"); P(b, "b"); P(m, "m"); P(d, "d");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_link, (long)a, (long)b), 0);
    struct ax_stat sa, sb;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)a, (long)&sa), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_stat, (long)b, (long)&sb), 0);
    AXT_EXPECT_EQ(sa.st_ino, sb.st_ino);
    AXT_EXPECT_EQ(sa.st_nlink, 2);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_link, (long)a, (long)b), -AX_EEXIST);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_link, (long)m, (long)b), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_link, BADPTR, (long)b), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_link, (long)a, BADPTR), -AX_EFAULT);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    P(dl, "dl");
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_link, (long)d, (long)dl), -AX_EPERM);     /* no hard links to dirs */
    rm("b"); rm("a"); rd("d");
}
// AXT-TEST: symlink_readlink
// AXT-COVERS: close,open,readlink,symlink,unlink,write
// AXT-ERRNO: readlink=EFAULT,EINVAL,ENOENT; symlink=EEXIST,EFAULT,ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(symlink_readlink) {
    AXT_NEEDS_SCRATCH();
    P(l, "l"); P(m, "m");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"target/xyz", (long)l), 0);   /* dangling is fine */
    char b[64];
    memset(b, 'Z', sizeof b);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_readlink, (long)l, (long)b, sizeof b), 10);
    AXT_EXPECT_TRUE(memcmp(b, "target/xyz", 10) == 0);
    AXT_EXPECT_EQ(b[10], 'Z');                                  /* no NUL terminator written */
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_readlink, (long)l, (long)b, 4), 4);          /* truncates silently */
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readlink, (long)l, (long)b, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_symlink, (long)"x", (long)l), -AX_EEXIST);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readlink, (long)m, (long)b, sizeof b), -AX_ENOENT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readlink, BADPTR, (long)b, sizeof b), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readlink, (long)l, BADPTR, sizeof b), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_symlink, BADPTR, (long)m), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_symlink, (long)"x", BADPTR), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_symlink, (long)"", (long)m), -AX_ENOENT);
    AXT_ASSERT_EQ(mk("f", ""), 0);
    P(f, "f");
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_readlink, (long)f, (long)b, sizeof b), -AX_EINVAL);  /* not a link */
    rm("f"); rm("l");
}
// AXT-TEST: symlink_follow_open_and_loop
// AXT-COVERS: close,open,read,symlink,unlink,write
// AXT-ERRNO: open=ELOOP
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(symlink_follow_open_and_loop) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("t", "hey"), 0);
    P(l, "l"); P(a, "loopa"); P(b, "loopb");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"t", (long)l), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)l, AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    char c[4] = {0};
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_read, fd, (long)c, 3), 3);
    axt_syscall1(AX_SYS_close, fd);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"loopb", (long)a), 0);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"loopa", (long)b), 0);
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_open, (long)a, AX_O_RDONLY, 0), -AX_ELOOP);
    rm("loopa"); rm("loopb"); rm("l"); rm("t");
}

/* ---- getdents64 ---- */
static int find_entry(const char *buf, long n, const char *name, int *type) {
    long off = 0;
    while (off < n) {
        const struct ax_dirent64 *e = (const struct ax_dirent64 *)(buf + off);
        if (e->d_reclen == 0) return -1;
        if (axt_strcmp(e->d_name, name) == 0) { *type = e->d_type; return 1; }
        off += e->d_reclen;
    }
    return 0;
}
// AXT-TEST: getdents64_lists_entries
// AXT-COVERS: close,getdents64,mkdir,open,rmdir,symlink,unlink,write
// AXT-ERRNO: 
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getdents64_lists_entries) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("f1", ""), 0);
    P(d, "sub"); P(l, "lnk");
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_mkdir, (long)d, 0700), 0);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_symlink, (long)"f1", (long)l), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(fd, 0);
    static char buf[4096] __attribute__((aligned(8)));
    long total = 0, n;
    static char all[8192];
    while ((n = axt_syscall3(AX_SYS_getdents64, fd, (long)buf, sizeof buf)) > 0) {
        if (total + n > (long)sizeof all) break;
        memcpy(all + total, buf, (axt_size_t)n);
        total += n;
    }
    AXT_EXPECT_EQ(n, 0);                                        /* end of directory */
    int t = -1;
    AXT_EXPECT_EQ(find_entry(all, total, ".", &t), 1);
    AXT_EXPECT_EQ(find_entry(all, total, "..", &t), 1);
    AXT_EXPECT_EQ(find_entry(all, total, "f1", &t), 1);
    AXT_EXPECT_EQ(t, AX_DT_REG);
    AXT_EXPECT_EQ(find_entry(all, total, "sub", &t), 1);
    AXT_EXPECT_EQ(t, AX_DT_DIR);
    AXT_EXPECT_EQ(find_entry(all, total, "lnk", &t), 1);
    AXT_EXPECT_EQ(t, AX_DT_LNK);
    AXT_EXPECT_EQ(find_entry(all, total, "nonesuch", &t), 0);
    /* records: 8-aligned reclen, header 19 bytes, name within reclen */
    long off = 0; int ok = 1;
    while (off < total) {
        const struct ax_dirent64 *e = (const struct ax_dirent64 *)(all + off);
        if (!e->d_reclen) {              /* would never advance: fail, do not hang */
            AXT_FAIL("getdents64 returned a record with d_reclen == 0");
            ok = 0;
            break;
        }
        if (e->d_reclen % 8 || e->d_reclen < 19 + axt_strlen(e->d_name) + 1) ok = 0;
        off += e->d_reclen;
    }
    AXT_EXPECT_TRUE(ok);
    AXT_EXPECT_EQ(off, total);
    axt_syscall1(AX_SYS_close, fd);
    rm("lnk"); rd("sub"); rm("f1");
}
// AXT-TEST: getdents64_errors
// AXT-COVERS: close,getdents64,open,unlink,write
// AXT-ERRNO: getdents64=EBADF,EFAULT,EINVAL,ENOTDIR
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(getdents64_errors) {
    AXT_NEEDS_SCRATCH();
    char buf[256];
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getdents64, -1, (long)buf, sizeof buf), -AX_EBADF);
    AXT_ASSERT_EQ(mk("a", ""), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getdents64, fd, (long)buf, sizeof buf), -AX_ENOTDIR);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
    fd = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getdents64, fd, BADPTR, 256), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_getdents64, fd, (long)buf, 4), -AX_EINVAL);   /* buffer too small */
    axt_syscall1(AX_SYS_close, fd);
}

/* ---- ftruncate / fsync ---- */
// AXT-TEST: ftruncate_shrink_grow
// AXT-COVERS: close,fstat,ftruncate,open,pread64,unlink,write
// AXT-ERRNO: ftruncate=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(ftruncate_shrink_grow) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "0123456789"), 0);
    long fd = path_open("a", AX_O_RDWR, 0);
    AXT_ASSERT_GE(fd, 0);
    struct ax_stat st;
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_ftruncate, fd, 4), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_fstat, fd, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 4);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_ftruncate, fd, 100), 0);
    AXT_EXPECT_EQ(axt_syscall2(AX_SYS_fstat, fd, (long)&st), 0);
    AXT_EXPECT_EQ(st.st_size, 100);
    char b[4];
    AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)b, 4, 50), 4);
    AXT_EXPECT_TRUE(b[0] == 0 && b[3] == 0);                    /* grown region reads zeros */
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_ftruncate, fd, -1), -AX_EINVAL);
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
}
// AXT-TEST: ftruncate_errors
// AXT-COVERS: close,ftruncate,open,unlink,write
// AXT-ERRNO: ftruncate=EBADF,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(ftruncate_errors) {
    AXT_NEEDS_SCRATCH();
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_ftruncate, -1, 0), -AX_EBADF);
    AXT_ASSERT_EQ(mk("a", "x"), 0);
    long fd = path_open("a", AX_O_RDONLY, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_ftruncate, fd, 0), -AX_EINVAL);   /* fd not open for writing */
    axt_syscall1(AX_SYS_close, fd);
    rm("a");
    fd = axt_syscall3(AX_SYS_open, (long)axt_dir, AX_O_RDONLY | AX_O_DIRECTORY, 0);
    AXT_ASSERT_GE(fd, 0);
    // LINUX-SEMANTICS: Axiovarn may differ, decide with L05
    AXT_EXPECT_ERRNO(axt_syscall2(AX_SYS_ftruncate, fd, 0), -AX_EINVAL);   /* directory (Linux: EINVAL) */
    axt_syscall1(AX_SYS_close, fd);
}
// AXT-TEST: fsync_basic_and_errors
// AXT-COVERS: close,fsync,open,unlink,write
// AXT-ERRNO: fsync=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(fsync_basic_and_errors) {
    AXT_NEEDS_SCRATCH();
    AXT_ASSERT_EQ(mk("a", "x"), 0);
    long fd = path_open("a", AX_O_RDWR, 0);
    AXT_ASSERT_GE(fd, 0);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_fsync, fd), 0);
    axt_syscall1(AX_SYS_close, fd);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_fsync, fd), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_fsync, -1), -AX_EBADF);
    rm("a");
}
