/* SPDX-License-Identifier: MIT */
/* T014 memory syscall compat tests: brk, mmap, munmap, mprotect, mremap, madvise.
 * msync, mlock and MAP_FIXED_NOREPLACE are not in the subset: documented skips.
 * No test faults on purpose (no SEGV). PROT_NONE is checked via write() returning EFAULT. */
#include "axt.h"

#define PG 4096UL
#define RW (AX_PROT_READ | AX_PROT_WRITE)
#define PRIV_ANON (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS)
#define TOP 0xfffffffffffff000UL

#define MMAP(a, l, p, f, fd, o) axt_syscall6(AX_SYS_mmap, (long)(a), (long)(l), (p), (f), (fd), (o))
#define MUNMAP(a, l) axt_syscall2(AX_SYS_munmap, (long)(a), (long)(l))
#define MPROT(a, l, p) axt_syscall3(AX_SYS_mprotect, (long)(a), (long)(l), (p))
#define MREMAP(a, o, n, f) axt_syscall5(AX_SYS_mremap, (long)(a), (long)(o), (long)(n), (f), 0)
#define MADV(a, l, v) axt_syscall3(AX_SYS_madvise, (long)(a), (long)(l), (v))
#define BRK(a) axt_syscall1(AX_SYS_brk, (long)(a))
/* ISERR: the value is in [-4095,-1], so it cannot be a valid address. Overflow tests pin only this,
 * not the errno, because Linux itself returns ENOMEM or EINVAL depending on which check fires first. */
#define ISERR(r) ((unsigned long)(r) > (unsigned long)-4096L)

/* Fault-free guards (core-dump rule): never dereference a mapping before the kernel has confirmed it is
 * usable. axm_rd: the kernel can read [p,p+n) (write() into a pipe, EFAULT otherwise).
 * axm_rw: also writable. It writes the bytes into a pipe and reads them back into the same place,
 * so the content is unchanged. n must be <= 16 KiB (fits the pipe buffer). Returns 1 if usable. */
static int axm_rd(long p, unsigned long n) {
    int pf[2];
    if (axt_syscall1(AX_SYS_pipe, (long)pf) != 0) return 0;
    int ok = axt_syscall3(AX_SYS_write, pf[1], p, (long)n) == (long)n;
    axt_syscall1(AX_SYS_close, pf[0]);
    axt_syscall1(AX_SYS_close, pf[1]);
    return ok;
}
static int axm_rw(long p, unsigned long n) {
    int pf[2];
    if (axt_syscall1(AX_SYS_pipe, (long)pf) != 0) return 0;
    int ok = axt_syscall3(AX_SYS_write, pf[1], p, (long)n) == (long)n
          && axt_syscall3(AX_SYS_read, pf[0], p, (long)n) == (long)n;
    axt_syscall1(AX_SYS_close, pf[0]);
    axt_syscall1(AX_SYS_close, pf[1]);
    return ok;
}
static long anon(unsigned long len) { return MMAP(0, len, RW, PRIV_ANON, -1, 0); }
static int all_zero(const unsigned char *p, unsigned long n) {
    for (unsigned long i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}

// AXT-TEST: brk_grow_shrink
// AXT-COVERS: brk
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(brk_grow_shrink) {
    long cur = BRK(0);
    AXT_ASSERT_TRUE(!ISERR(cur) && cur > 0);
    long n = BRK(cur + 2 * PG);
    AXT_ASSERT_GE(n, cur + (long)(2 * PG));
    AXT_ASSERT_TRUE(axm_rw(cur, PG + 2));              /* guard: p[0], p[PG+1] */
    volatile char *p = (char *)cur;
    p[0] = 1; p[PG + 1] = 2;
    AXT_EXPECT_TRUE(p[0] == 1 && p[PG + 1] == 2);
    AXT_EXPECT_EQ(BRK(cur), cur);
    AXT_EXPECT_EQ(BRK(0), cur);
}

// AXT-TEST: brk_failure_returns_current
// AXT-COVERS: brk
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(brk_failure_returns_current) {
    long cur = BRK(0);
    AXT_EXPECT_EQ(BRK(-(long)PG), cur);   /* Linux: failure returns the unchanged break */
    AXT_EXPECT_EQ(BRK(0), cur);
}

// AXT-TEST: mmap_anon_private
// AXT-COVERS: mmap,munmap
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_anon_private) {
    long a = anon(3 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_EXPECT_EQ(a & (long)(PG - 1), 0);
    AXT_ASSERT_TRUE(axm_rw(a, 3 * PG));                /* guard: all_zero, memset, last byte */
    AXT_EXPECT_TRUE(all_zero((unsigned char *)a, 3 * PG));
    memset((void *)a, 0xAB, 3 * PG);
    AXT_EXPECT_EQ(((unsigned char *)a)[3 * PG - 1], 0xAB);
    AXT_EXPECT_EQ(MUNMAP(a, 3 * PG), 0);
}

// AXT-TEST: mmap_len_zero
// AXT-COVERS: mmap
// AXT-ERRNO: mmap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_len_zero) { AXT_EXPECT_ERRNO(anon(0), -AX_EINVAL); }

// AXT-TEST: mmap_bad_fd
// AXT-COVERS: mmap
// AXT-ERRNO: mmap=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_bad_fd) {
    AXT_EXPECT_ERRNO(MMAP(0, PG, AX_PROT_READ, AX_MAP_PRIVATE, 9999, 0), -AX_EBADF);
}

// AXT-TEST: mmap_misaligned_fixed_addr
// AXT-COVERS: mmap,munmap
// AXT-ERRNO: mmap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_misaligned_fixed_addr) {
    long a = anon(2 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_EXPECT_ERRNO(MMAP(a + 1, PG, RW, PRIV_ANON | AX_MAP_FIXED, -1, 0), -AX_EINVAL);
    AXT_EXPECT_EQ(MUNMAP(a, 2 * PG), 0);
}

// AXT-TEST: mmap_neither_shared_nor_private
// AXT-COVERS: mmap
// AXT-ERRNO: mmap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_neither_shared_nor_private) {
    AXT_EXPECT_ERRNO(MMAP(0, PG, AX_PROT_READ, AX_MAP_ANONYMOUS, -1, 0), -AX_EINVAL);
}

// AXT-TEST: mmap_fixed_replaces
// AXT-COVERS: mmap,munmap
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_fixed_replaces) {
    long a = anon(4 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_TRUE(axm_rw(a, 2 * PG));                /* guard: a[0], a[PG] writes */
    *(char *)a = 7;
    ((char *)a)[PG] = 9;
    AXT_ASSERT_EQ(MMAP(a + PG, PG, RW, PRIV_ANON | AX_MAP_FIXED, -1, 0), a + (long)PG);
    AXT_ASSERT_TRUE(axm_rw(a, 2 * PG));                /* guard: reads after the replace */
    AXT_EXPECT_EQ(*(char *)a, 7);
    AXT_EXPECT_EQ(((char *)a)[PG], 0);   /* replaced page is fresh zero */
    AXT_EXPECT_EQ(MUNMAP(a, 4 * PG), 0);
}

// AXT-TEST: mmap_fixed_noreplace
// AXT-COVERS: mmap,munmap
// AXT-ERRNO: mmap=EEXIST
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_fixed_noreplace) {
    long a = anon(2 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    long r = MMAP(a, PG, RW, PRIV_ANON | AX_MAP_FIXED_NOREPLACE, -1, 0);
    AXT_EXPECT_ERRNO(r, -AX_EEXIST);                   /* occupied range must not be replaced */
    AXT_EXPECT_EQ(MUNMAP(a + PG, PG), 0);
    AXT_ASSERT_TRUE(axm_rw(a, PG));                    /* guard: a[0] write */
    ((char *)a)[0] = 3;
    AXT_EXPECT_EQ(MUNMAP(a, PG), 0);
    long b = MMAP(a, PG, RW, PRIV_ANON | AX_MAP_FIXED_NOREPLACE, -1, 0);  /* now free: succeeds at exactly a */
    AXT_EXPECT_EQ(b, a);
    if (!ISERR(b) && axm_rw(b, PG)) { AXT_EXPECT_EQ(*(char *)b, 0); MUNMAP(b, PG); }  /* guard: b[0] read */
    else AXT_FAIL("noreplace result not usable");
}

// AXT-TEST: mmap_file_private_and_shared
// AXT-COVERS: mmap,munmap,open,pread64,write
// AXT-ERRNO: mmap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_file_private_and_shared) {
    char path[128];
    AXT_ASSERT_EQ(axt_path(path, sizeof path, "f"), 0);
    long fd = axt_syscall3(AX_SYS_open, (long)path, AX_O_RDWR | AX_O_CREAT | AX_O_EXCL, 0600);
    AXT_ASSERT_GE(fd, 0);
    axt_syscall1(AX_SYS_unlink, (long)path);
    char buf[PG];
    memset(buf, 'x', PG);
    AXT_ASSERT_EQ(axt_syscall3(AX_SYS_write, fd, (long)buf, PG), (long)PG);
    long a = MMAP(0, PG, RW, AX_MAP_PRIVATE, fd, 0);
    long s = MMAP(0, PG, RW, AX_MAP_SHARED, fd, 0);
    AXT_EXPECT_TRUE(!ISERR(a));
    AXT_EXPECT_TRUE(!ISERR(s));
    char c = 0;
    if (!ISERR(a)) {
        AXT_ASSERT_TRUE(axm_rw(a, PG));                /* guard: a[10] read and write */
        AXT_EXPECT_EQ(((char *)a)[10], 'x');
        ((char *)a)[10] = 'P';                         /* private: must not reach the file */
        AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)&c, 1, 10), 1);
        AXT_EXPECT_EQ(c, 'x');
        MUNMAP(a, PG);
    }
    if (!ISERR(s)) {
        AXT_ASSERT_TRUE(axm_rw(s, PG));                /* guard: s[20] write */
        ((char *)s)[20] = 'S';                         /* shared: visible through the file */
        c = 0;
        AXT_EXPECT_EQ(axt_syscall4(AX_SYS_pread64, fd, (long)&c, 1, 20), 1);
        AXT_EXPECT_EQ(c, 'S');
        MUNMAP(s, PG);
    }
    AXT_EXPECT_ERRNO(MMAP(0, PG, AX_PROT_READ, AX_MAP_PRIVATE, fd, 1), -AX_EINVAL); /* offset not page aligned */
    axt_syscall1(AX_SYS_close, fd);
}

// AXT-TEST: mmap_overflow_lengths
// AXT-COVERS: mmap
// AXT-ERRNO: mmap=ENOMEM|EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mmap_overflow_lengths) {
    AXT_EXPECT_TRUE(ISERR(anon(0x7fffffffffffffffUL)));
    AXT_EXPECT_TRUE(ISERR(anon(0x8000000000000000UL)));
    AXT_EXPECT_TRUE(ISERR(anon(~0UL)));
    AXT_EXPECT_TRUE(ISERR(anon(~0UL - PG + 2)));       /* page round-up wraps to 0 */
    AXT_EXPECT_TRUE(ISERR(MMAP(TOP, 2 * PG, AX_PROT_READ, PRIV_ANON | AX_MAP_FIXED, -1, 0))); /* addr+len wraps */
}

// AXT-TEST: munmap_edges
// AXT-COVERS: munmap
// AXT-ERRNO: munmap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(munmap_edges) {
    long a = anon(3 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_EXPECT_EQ(MUNMAP(a + PG, PG), 0);              /* punch a hole */
    AXT_EXPECT_EQ(MUNMAP(a + PG, PG), 0);              /* unmapped range is not an error */
    AXT_EXPECT_ERRNO(MUNMAP(a, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MUNMAP(a + 1, PG), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MUNMAP(a, ~0UL), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MUNMAP(TOP, 2 * PG), -AX_EINVAL); /* addr+len wraps */
    AXT_EXPECT_EQ(MUNMAP(a, 3 * PG), 0);
}

// AXT-TEST: mprotect_readback_and_efault
// AXT-COVERS: mprotect,write,pipe
// AXT-ERRNO: mprotect=EINVAL; mprotect=ENOMEM; write=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mprotect_readback_and_efault) {
    long a = anon(3 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_EQ(MUNMAP(a + 2 * PG, PG), 0);          /* guarantee an unmapped page after the region */
    char *p = (char *)a;
    AXT_ASSERT_TRUE(axm_rw(a, 2 * PG));                /* guard: p[0] write */
    p[0] = 'k';
    AXT_ASSERT_EQ(MPROT(a, 2 * PG, AX_PROT_READ), 0);
    AXT_ASSERT_TRUE(axm_rd(a, 2 * PG));                /* guard: p[0] read (read-only now) */
    AXT_EXPECT_EQ(p[0], 'k');
    int pf[2];
    AXT_ASSERT_EQ(axt_syscall1(AX_SYS_pipe, (long)pf), 0);
    AXT_EXPECT_EQ(MPROT(a, PG, AX_PROT_NONE), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_write, pf[1], (long)p, 1), -AX_EFAULT); /* no fault taken */
    AXT_ASSERT_EQ(MPROT(a, PG, RW), 0);
    AXT_ASSERT_TRUE(axm_rw(a, PG));                    /* guard: p[1] write */
    p[1] = 'w';
    AXT_EXPECT_TRUE(p[1] == 'w' && p[0] == 'k');
    AXT_EXPECT_ERRNO(MPROT(a + 1, PG, AX_PROT_READ), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MPROT(a, PG, 0x80000000), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MPROT(a + 2 * PG, PG, AX_PROT_READ), -AX_ENOMEM);
    AXT_EXPECT_TRUE(ISERR(MPROT(a, ~0UL, AX_PROT_READ)));
    AXT_EXPECT_TRUE(ISERR(MPROT(TOP, 2 * PG, AX_PROT_READ)));
    axt_syscall1(AX_SYS_close, pf[0]);
    axt_syscall1(AX_SYS_close, pf[1]);
    MUNMAP(a, 2 * PG);
}

// AXT-TEST: mremap_grow_shrink_errors
// AXT-COVERS: mremap,munmap
// AXT-ERRNO: mremap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mremap_grow_shrink_errors) {
    long a = anon(2 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_TRUE(axm_rw(a, 2 * PG));                /* guard: memset */
    memset((void *)a, 'm', 2 * PG);
    long g = MREMAP(a, 2 * PG, 4 * PG, AX_MREMAP_MAYMOVE);
    AXT_ASSERT_TRUE(!ISERR(g));
    AXT_ASSERT_TRUE(axm_rd(g, 4 * PG));                /* guard: g[0], g[2PG-1], g[3PG] reads */
    AXT_EXPECT_TRUE(((char *)g)[0] == 'm' && ((char *)g)[2 * PG - 1] == 'm');
    AXT_EXPECT_EQ(((char *)g)[3 * PG], 0);
    AXT_EXPECT_EQ(MREMAP(g, 4 * PG, PG, 0), g);        /* shrink stays in place */
    AXT_EXPECT_ERRNO(MREMAP(g, PG, 2 * PG, AX_MREMAP_MAYMOVE | 0x80), -AX_EINVAL); /* unknown flag */
    AXT_EXPECT_ERRNO(MREMAP(g + 1, PG, PG, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MREMAP(g, PG, 0, AX_MREMAP_MAYMOVE), -AX_EINVAL);
    AXT_EXPECT_TRUE(ISERR(MREMAP(g, PG, 0x7fffffffffffffffUL, AX_MREMAP_MAYMOVE)));
    MUNMAP(g, PG);
}

// AXT-TEST: madvise_dontneed_zero_fills
// AXT-COVERS: madvise,munmap
// AXT-ERRNO: madvise=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(madvise_dontneed_zero_fills) {
    long a = anon(2 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_TRUE(axm_rw(a, 2 * PG));                /* guard: memset */
    memset((void *)a, 0x5a, 2 * PG);
    AXT_EXPECT_EQ(MADV(a, 2 * PG, AX_MADV_DONTNEED), 0);
    AXT_ASSERT_TRUE(axm_rd(a, 2 * PG));                /* guard: all_zero read */
    AXT_EXPECT_TRUE(all_zero((unsigned char *)a, 2 * PG));
    AXT_EXPECT_ERRNO(MADV(a + 1, PG, AX_MADV_DONTNEED), -AX_EINVAL);
    AXT_EXPECT_ERRNO(MADV(a, PG, 9999), -AX_EINVAL);
    AXT_EXPECT_TRUE(ISERR(MADV(a, ~0UL, AX_MADV_DONTNEED)));
    MUNMAP(a, 2 * PG);
}

// AXT-TEST: msync
// AXT-COVERS:
// AXT-ERRNO:
// AXT-EVIDENCE: NONE (skipped: msync not in subset)
AXT_TEST(msync) { AXT_SKIP("msync not in subset (syscall.h)"); }
// AXT-TEST: mlock
// AXT-COVERS:
// AXT-ERRNO:
// AXT-EVIDENCE: NONE (skipped: mlock not in subset)
AXT_TEST(mlock) { AXT_SKIP("mlock not in subset (syscall.h)"); }

// AXT-TEST: munmap_partial
// AXT-COVERS: mmap,munmap
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(munmap_partial) {
    long a = anon(4 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_TRUE(axm_rw(a, 4 * PG));                /* guard: memset */
    memset((void *)a, 0x11, 4 * PG);
    AXT_ASSERT_EQ(MUNMAP(a + PG, 2 * PG), 0);          /* unmap the middle two pages */
    AXT_ASSERT_TRUE(axm_rd(a, PG) && axm_rd(a + 3 * PG, PG)); /* guard: head and tail reads */
    AXT_EXPECT_EQ(((unsigned char *)a)[PG - 1], 0x11); /* head survives */
    AXT_EXPECT_EQ(((unsigned char *)a)[3 * PG], 0x11); /* tail survives */
    AXT_EXPECT_ERRNO(MPROT(a + PG, PG, AX_PROT_READ), -AX_ENOMEM); /* hole really is unmapped */
    AXT_EXPECT_EQ(MUNMAP(a, PG), 0);
    AXT_EXPECT_EQ(MUNMAP(a + 3 * PG, PG), 0);
}

// AXT-TEST: mprotect_unmapped_enomem
// AXT-COVERS: mmap,munmap,mprotect
// AXT-ERRNO: mprotect=ENOMEM
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mprotect_unmapped_enomem) {
    long a = anon(2 * PG);
    AXT_ASSERT_TRUE(!ISERR(a));
    AXT_ASSERT_EQ(MUNMAP(a, 2 * PG), 0);
    AXT_EXPECT_ERRNO(MPROT(a, 2 * PG, AX_PROT_READ), -AX_ENOMEM);
}

// AXT-TEST: brk_idempotent
// AXT-COVERS: brk
// AXT-ERRNO:
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(brk_idempotent) {
    long cur = BRK(0);
    AXT_ASSERT_TRUE(!ISERR(cur));
    AXT_EXPECT_EQ(BRK(0), cur);
    AXT_EXPECT_EQ(BRK(cur), cur);                      /* setting to the current value is a no-op */
    long n = BRK(cur + PG);
    AXT_EXPECT_EQ(BRK(n), n);
    AXT_EXPECT_EQ(BRK(0), n);
    AXT_EXPECT_EQ(BRK(cur), cur);
}

// AXT-TEST: mremap_fixed
// AXT-COVERS: mremap,mmap,munmap,mprotect
// AXT-ERRNO: mprotect=ENOMEM; mremap=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(mremap_fixed) {
    long a = anon(2 * PG), t = anon(PG);
    AXT_ASSERT_TRUE(!ISERR(a) && !ISERR(t));
    AXT_ASSERT_EQ(MUNMAP(t, PG), 0);                   /* target is free; MREMAP_FIXED would replace it anyway */
    AXT_ASSERT_TRUE(axm_rw(a, PG));                    /* guard: memset */
    memset((void *)a, 'f', PG);
    long r = axt_syscall5(AX_SYS_mremap, a, PG, PG, AX_MREMAP_MAYMOVE | AX_MREMAP_FIXED, t);
    AXT_EXPECT_EQ(r, t);
    if (r == t) {
        AXT_ASSERT_TRUE(axm_rd(t, PG));                /* guard: *t read */
        AXT_EXPECT_EQ(*(char *)t, 'f');
        AXT_EXPECT_ERRNO(MPROT(a, PG, AX_PROT_READ), -AX_ENOMEM); /* old range unmapped */
        MUNMAP(t, PG);
    }
    MUNMAP(a + PG, PG);
    AXT_EXPECT_ERRNO(axt_syscall5(AX_SYS_mremap, a + PG, PG, PG, AX_MREMAP_FIXED, t), -AX_EINVAL); /* FIXED needs MAYMOVE */
}
