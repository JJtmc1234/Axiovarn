/* SPDX-License-Identifier: MIT */
/* axt.h: Axiovarn syscall-compat test framework (T014). Freestanding C, x86-64, no libc.
 *
 * One group = one .c file = one static executable. Include this header in exactly ONE
 * translation unit per group (extra .c files may be #included into it). The header
 * provides _start, memcpy/memset/memmove/memcmp (the compiler may emit calls to them) and
 * the runner, so a group file only contains tests:
 *
 *     #include "axt.h"
 *     AXT_TEST(getpid_positive) {                 // body is `static void name(void)`
 *         AXT_EXPECT_TRUE(axt_syscall0(AX_SYS_getpid) > 0);
 *     }
 *     AXT_TEST(close_badfd) {
 *         AXT_EXPECT_ERRNO(axt_syscall1(AX_SYS_close, -1), -AX_EBADF);
 *     }
 *
 * Build:  gcc -static -nostdlib -ffreestanding -fno-pie -no-pie -fno-stack-protector \
 *             -fno-toplevel-reorder -I kernel/include -I <this dir> group.c -o group
 * (framework/common.sh keeps the flags in AXT_CFLAGS). Test sources use the AX_E* and
 * AX_SYS_* names from kernel/include/ax/syscall.h and abi_types.h, never Linux headers.
 *
 * Output (stdout, fd 1, TAP-like, one write per line):
 *     # axt group start
 *     ok N name
 *     ok N name # SKIP reason
 *     not ok N name # first failure (file:line what got want) [+K more]
 *     SUMMARY pass=X fail=Y skip=Z
 * Exit via exit_group: 0 only if fail=0, else 1. Skipped tests do not fail the run.
 *
 * Independence: every test gets its own empty directory `axt_dir` (a path string) below
 * the scratch root. Scratch root = argv[1] if given (its parent must exist: the runner makes the root with one non-recursive mkdir and removes it at the end; an existing root is reused, not removed), else
 * /tmp/axt.<pid>. After the test the runner rmdir()s axt_dir; if that fails because the
 * test left files behind, the test is reported FAILED ("left files in axt_dir").
 * Use axt_path(buf, size, "name") to build paths inside axt_dir.
 *
 * Early kernels / QEMU: compile with -DAXT_NO_SCRATCH when mkdir/rmdir/open may not exist yet. Then the
 * runner makes no scratch dirs and does no leftover check, axt_dir is NULL and axt_path() returns
 * -AX_ENOSYS. Tests that need the scratch fs start with AXT_NEEDS_SCRATCH(); (a no-op by default, a
 * SKIP "needs scratch fs" under AXT_NO_SCRATCH). Default (host) mode stays strict.
 *
 * Macros (EXPECT_* record a failure and continue; ASSERT_* record and return from the test):
 *     AXT_TEST(name)                     define and register a test case
 *     AXT_EXPECT_EQ(a, b)                a == b (compared as long)
 *     AXT_EXPECT_NE(a, b)  AXT_EXPECT_GE(a, b)
 *     AXT_EXPECT_TRUE(cond)
 *     AXT_EXPECT_ERRNO(call, -AX_EXXX)   call evaluated once; must return exactly that value
 *     AXT_ASSERT_EQ / _TRUE / _GE / _ERRNO   same, but `return` on failure
 *     AXT_SKIP(reason)                   mark skipped and return (feature not in the subset)
 *     AXT_FAIL(msg)                      unconditional failure
 *   A test that leaves a child process (zombie or running) behind fails ("leaked child").
 *   A test with zero assertions and no skip is reported "not ok ... # no assertions".
 *   Fork tests: never fork by hand and return in the child. Use axt_spawn(fn) / AXT_EXPECT_CHILD_OK(pid)
 *   below: the child runs fn, never returns into the runner, and exits via exit_group.
 * Raw syscalls (Linux convention, returns -errno as-is):
 *     long axt_syscall0(nr) ... axt_syscall6(nr, a1..a6)
 * No core dumps: axt_start() makes the process non-dumpable (prctl PR_SET_DUMPABLE=0, raw syscall 157,
 *   before any test body runs) so a crashing test cannot trigger systemd-coredump / a desktop
 *   notification. fork() children inherit the bit, but execve() RESETS it to 1: a test that execs a
 *   child (even via axt_spawn) must call axt_make_nondumpable() in the new image before anything that
 *   can fault. Not a licence to fault: tests still must not raise SEGV/ABRT/BUS/FPE/ILL. ENOSYS (an
 *   early Axiovarn kernel without prctl) is ignored; any other failure prints a "# warning" line.
 * Helpers: axt_strlen, axt_strcmp, axt_path, axt_puts (stdout line), axt_exit.
 */
#ifndef AXT_H
#define AXT_H

#include <ax/syscall.h>
#include <ax/abi_types.h>

typedef unsigned long axt_size_t;

/* ---- raw syscalls ---- */
static inline long axt_syscall0(long nr) {
    long r; __asm__ volatile("syscall" : "=a"(r) : "a"(nr) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall1(long nr, long a1) {
    long r; __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall2(long nr, long a1, long a2) {
    long r; __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall3(long nr, long a1, long a2, long a3) {
    long r; __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall4(long nr, long a1, long a2, long a3, long a4) {
    long r; register long r10 __asm__("r10") = a4;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall5(long nr, long a1, long a2, long a3, long a4, long a5) {
    long r; register long r10 __asm__("r10") = a4; register long r8 __asm__("r8") = a5;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8) : "rcx", "r11", "memory"); return r;
}
static inline long axt_syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    long r; register long r10 __asm__("r10") = a4; register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return r;
}

/* ---- tiny string helpers ---- */
static inline axt_size_t axt_strlen(const char *s) { axt_size_t n = 0; while (s[n]) n++; return n; }
static inline int axt_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

/* ---- runner state ---- */
struct axt_case { const char *name; void (*fn)(void); };
#define AXT_SECTION __attribute__((used, section("axt_tests"), aligned(16)))

#define AXT_REASON_MAX 300
static const char *axt_dir;               /* this test's private empty directory */
static const char *axt_cur_name;
static int axt_cur_failed, axt_cur_extra, axt_cur_skipped, axt_cur_asserts;
static long axt_runner_pid;
static char axt_reason[AXT_REASON_MAX];
static char axt_skip_reason[AXT_REASON_MAX];
static int axt_npass, axt_nfail, axt_nskip;
static char axt_scratch_root[256];
static char axt_dir_buf[300] __attribute__((unused));

/* line buffer helpers */
struct axt_buf { char b[512]; int n; };
static inline void axt_bputs(struct axt_buf *o, const char *s) {
    while (*s && o->n < (int)sizeof o->b - 1) o->b[o->n++] = *s++;
}
static inline void axt_bputl(struct axt_buf *o, long v) {
    char t[24]; int i = 0; unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;
    if (v < 0) axt_bputs(o, "-");
    do { t[i++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (i) { char c[2] = { t[--i], 0 }; axt_bputs(o, c); }
}
static inline void axt_bflush(struct axt_buf *o) {
    int off = 0;
    if (o->n < (int)sizeof o->b) o->b[o->n++] = '\n'; else o->b[o->n - 1] = '\n';
    while (off < o->n) {
        long w = axt_syscall3(AX_SYS_write, 1, (long)(o->b + off), o->n - off);
        if (w == -AX_EINTR) continue;
        if (w <= 0) break;
        off += (int)w;
    }
    o->n = 0;
}
static inline void axt_puts(const char *s) { struct axt_buf o = { .n = 0 }; axt_bputs(&o, s); axt_bflush(&o); }
static inline void axt_exit(int code) {
    for (;;) axt_syscall1(AX_SYS_exit_group, code);
}

/* Build "<axt_dir>/<name>" into buf. Returns 0, or -AX_ENAMETOOLONG. */
#ifdef AXT_NO_SCRATCH
static inline int axt_path(char *buf, axt_size_t size, const char *name) { (void)buf; (void)size; (void)name; return -AX_ENOSYS; }
#else
static inline int axt_path(char *buf, axt_size_t size, const char *name) {
    axt_size_t a = axt_strlen(axt_dir), b = axt_strlen(name);
    if (a + 1 + b + 1 > size) return -AX_ENAMETOOLONG;
    for (axt_size_t i = 0; i < a; i++) buf[i] = axt_dir[i];
    buf[a] = '/';
    for (axt_size_t i = 0; i <= b; i++) buf[a + 1 + i] = name[i];
    return 0;
}
#endif

/* Record a failure: the first one is kept as the reason, later ones only counted. */
static inline void axt_record_fail(const char *file, int line, const char *what, long got, long want, int has_vals) {
    if (axt_cur_failed) { axt_cur_extra++; return; }
    axt_cur_failed = 1;
    struct axt_buf o = { .n = 0 };
    axt_bputs(&o, file); axt_bputs(&o, ":"); axt_bputl(&o, line); axt_bputs(&o, " "); axt_bputs(&o, what);
    if (has_vals) { axt_bputs(&o, " got="); axt_bputl(&o, got); axt_bputs(&o, " want="); axt_bputl(&o, want); }
    int i; for (i = 0; i < o.n && i < AXT_REASON_MAX - 1; i++) axt_reason[i] = o.b[i];
    axt_reason[i] = 0;
}

#define AXT_TEST(name) \
    static void axt_fn_##name(void); \
    static const struct axt_case axt_case_##name AXT_SECTION = { #name, axt_fn_##name }; \
    static void axt_fn_##name(void)

#define AXT_FAIL(msg) (axt_cur_asserts++, axt_record_fail(__FILE__, __LINE__, (msg), 0, 0, 0))
#define AXT_EXPECT_TRUE(c) do { axt_cur_asserts++; if (!(c)) axt_record_fail(__FILE__, __LINE__, "expected true: " #c, 0, 0, 0); } while (0)
#define AXT_EXPECT_EQ(a, b) do { axt_cur_asserts++; long axt_a = (long)(a), axt_b = (long)(b); \
    if (axt_a != axt_b) axt_record_fail(__FILE__, __LINE__, #a " == " #b, axt_a, axt_b, 1); } while (0)
#define AXT_EXPECT_NE(a, b) do { axt_cur_asserts++; long axt_a = (long)(a), axt_b = (long)(b); \
    if (axt_a == axt_b) axt_record_fail(__FILE__, __LINE__, #a " != " #b, axt_a, axt_b, 1); } while (0)
#define AXT_EXPECT_GE(a, b) do { axt_cur_asserts++; long axt_a = (long)(a), axt_b = (long)(b); \
    if (axt_a < axt_b) axt_record_fail(__FILE__, __LINE__, #a " >= " #b, axt_a, axt_b, 1); } while (0)
#define AXT_EXPECT_ERRNO(call, err) do { axt_cur_asserts++; long axt_a = (long)(call), axt_b = (long)(err); \
    if (axt_a != axt_b) axt_record_fail(__FILE__, __LINE__, #call " errno " #err, axt_a, axt_b, 1); } while (0)

#define AXT_ASSERT_TRUE(c) do { axt_cur_asserts++; if (!(c)) { axt_record_fail(__FILE__, __LINE__, "assert true: " #c, 0, 0, 0); return; } } while (0)
#define AXT_ASSERT_EQ(a, b) do { axt_cur_asserts++; long axt_a = (long)(a), axt_b = (long)(b); \
    if (axt_a != axt_b) { axt_record_fail(__FILE__, __LINE__, #a " == " #b, axt_a, axt_b, 1); return; } } while (0)
#define AXT_ASSERT_GE(a, b) do { axt_cur_asserts++; long axt_a = (long)(a), axt_b = (long)(b); \
    if (axt_a < axt_b) { axt_record_fail(__FILE__, __LINE__, #a " >= " #b, axt_a, axt_b, 1); return; } } while (0)
#define AXT_ASSERT_ERRNO(call, err) do { axt_cur_asserts++; long axt_a = (long)(call), axt_b = (long)(err); \
    if (axt_a != axt_b) { axt_record_fail(__FILE__, __LINE__, #call " errno " #err, axt_a, axt_b, 1); return; } } while (0)

#define AXT_SKIP(reason) do { axt_cur_skipped = 1; \
    const char *axt_r = (reason); int axt_i; \
    for (axt_i = 0; axt_r[axt_i] && axt_i < AXT_REASON_MAX - 1; axt_i++) axt_skip_reason[axt_i] = axt_r[axt_i]; \
    axt_skip_reason[axt_i] = 0; return; } while (0)
#ifdef AXT_NO_SCRATCH
#define AXT_NEEDS_SCRATCH() AXT_SKIP("needs scratch fs")
#else
#define AXT_NEEDS_SCRATCH() do { } while (0)
#endif


/* ---- fork helpers ---- */
/* Fork; in the child run fn(), report any AXT_* failure the child recorded, and exit_group with
 * fn's result (or 1 on recorded failure). The child never returns into the runner.
 * Returns the child pid, or -errno. */
static inline long axt_spawn(int (*fn)(void)) {
    long pid = axt_syscall0(AX_SYS_fork);
    if (pid != 0) return pid;
    int rc = fn();
    if (axt_cur_failed) {
        struct axt_buf o = { .n = 0 };
        axt_bputs(&o, "# child failure: "); axt_bputs(&o, axt_reason); axt_bflush(&o);
        if (rc == 0) rc = 1;
    }
    axt_exit(rc);
    return 0;
}
/* wait4(pid) -> raw status, or -errno. */
static inline long axt_wait(long pid, int *status) {
    return axt_syscall4(AX_SYS_wait4, pid, (long)status, 0, 0);
}
#define AXT_EXPECT_CHILD_OK(pid) do { axt_cur_asserts++; long axt_p = (pid); int axt_st = -1; \
    long axt_w = axt_p > 0 ? axt_wait(axt_p, &axt_st) : axt_p; \
    if (axt_w != axt_p || axt_st != 0) axt_record_fail(__FILE__, __LINE__, "child did not exit 0 (got=wait4 result, status in want)", axt_w, axt_st, 1); } while (0)


/* After each test: any child left behind (zombie or still running) is a leak and fails the test.
 * wait4(-1, WNOHANG): -ECHILD = clean; >0 = zombie (reaped here); 0 = live child (cannot reap). ENOSYS = ignored. */
static inline void axt_leak_check(void) {
    for (;;) {
        int st;
        long w = axt_syscall4(AX_SYS_wait4, -1, (long)&st, 1 /* WNOHANG */, 0);
        if (w == -AX_ECHILD || w == -AX_ENOSYS) return;
        if (w > 0) { axt_record_fail(__FILE__, __LINE__, "leaked child (zombie reaped by the runner)", w, 0, 1); continue; }
        if (w == 0) { axt_record_fail(__FILE__, __LINE__, "leaked child (still running)", 0, 0, 0); return; }
        return;
    }
}

/* Clear the dumpable bit (prctl(PR_SET_DUMPABLE, 0)). Returns 0 or -errno. Call again after execve(). */
static inline long axt_make_nondumpable(void) {
    return axt_syscall5(157 /* prctl */, 4 /* PR_SET_DUMPABLE */, 0, 0, 0, 0);
}
/* prctl(PR_GET_DUMPABLE): 0/1/2, or -errno. */
static inline long axt_get_dumpable(void) {
    return axt_syscall5(157 /* prctl */, 3 /* PR_GET_DUMPABLE */, 0, 0, 0, 0);
}

/* ---- compiler-required mem functions (no loop->memcpy rewriting inside them) ---- */
#define AXT_NOPAT __attribute__((used, optimize("no-tree-loop-distribute-patterns")))
AXT_NOPAT void *memcpy(void *d, const void *s, axt_size_t n) {
    unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d;
}
AXT_NOPAT void *memmove(void *d, const void *s, axt_size_t n) {
    unsigned char *a = d; const unsigned char *b = s;
    if (a < b) { while (n--) *a++ = *b++; } else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
AXT_NOPAT void *memset(void *d, int c, axt_size_t n) {
    unsigned char *a = d; while (n--) *a++ = (unsigned char)c; return d;
}
AXT_NOPAT int memcmp(const void *x, const void *y, axt_size_t n) {
    const unsigned char *a = x, *b = y;
    while (n--) { if (*a != *b) return *a - *b; a++; b++; }
    return 0;
}

/* ---- runner ---- */
extern const struct axt_case __start_axt_tests[], __stop_axt_tests[];

static inline void axt_report(int num, const char *name) {
    struct axt_buf o = { .n = 0 };
    if (axt_cur_skipped && !axt_cur_failed) {
        axt_nskip++;
        axt_bputs(&o, "ok "); axt_bputl(&o, num); axt_bputs(&o, " "); axt_bputs(&o, name);
        axt_bputs(&o, " # SKIP "); axt_bputs(&o, axt_skip_reason);
    } else if (axt_cur_failed) {
        axt_nfail++;
        axt_bputs(&o, "not ok "); axt_bputl(&o, num); axt_bputs(&o, " "); axt_bputs(&o, name);
        axt_bputs(&o, " # "); axt_bputs(&o, axt_reason);
        if (axt_cur_extra) { axt_bputs(&o, " [+"); axt_bputl(&o, axt_cur_extra); axt_bputs(&o, " more]"); }
    } else if (axt_cur_asserts == 0) {
        axt_nfail++;
        axt_bputs(&o, "not ok "); axt_bputl(&o, num); axt_bputs(&o, " "); axt_bputs(&o, name);
        axt_bputs(&o, " # no assertions");
    } else {
        axt_npass++;
        axt_bputs(&o, "ok "); axt_bputl(&o, num); axt_bputs(&o, " "); axt_bputs(&o, name);
    }
    axt_bflush(&o);
}

__attribute__((used)) void axt_start(long *sp) {
    /* First thing, before any test (or anything that could fault) runs. */
    long nd = axt_make_nondumpable();
    long argc = sp[0];
    char **argv = (char **)(sp + 1);
    long pid = axt_syscall0(AX_SYS_getpid);
    axt_runner_pid = pid;
    int made_root = 0;

    if (argc >= 2 && axt_strlen(argv[1]) < sizeof axt_scratch_root - 20) {
        axt_size_t n = axt_strlen(argv[1]);
        for (axt_size_t i = 0; i <= n; i++) axt_scratch_root[i] = argv[1][i];
    } else {
        struct axt_buf o = { .n = 0 };
        axt_bputs(&o, "/tmp/axt."); axt_bputl(&o, pid);
        for (int i = 0; i <= o.n && i < (int)sizeof axt_scratch_root; i++) axt_scratch_root[i] = i < o.n ? o.b[i] : 0;
    }
    (void)made_root;
#ifndef AXT_NO_SCRATCH
    long mr = axt_syscall2(AX_SYS_mkdir, (long)axt_scratch_root, 0700);
    if (mr == 0) made_root = 1;
    else if (mr != -AX_EEXIST) {
        struct axt_buf o = { .n = 0 };
        axt_bputs(&o, "not ok 0 scratch-root # cannot create "); axt_bputs(&o, axt_scratch_root);
        axt_bputs(&o, " errno="); axt_bputl(&o, -mr); axt_bflush(&o);
        axt_puts("SUMMARY pass=0 fail=1 skip=0");
        axt_exit(1);
    }

#endif
    if (nd != 0 && nd != -AX_ENOSYS) axt_puts("# warning: could not clear the dumpable bit (PR_SET_DUMPABLE failed)");
    axt_puts("# axt group start");
    int num = 0;
    for (const struct axt_case *c = __start_axt_tests; c < __stop_axt_tests; c++) {
        num++;
        axt_cur_name = c->name; axt_cur_failed = 0; axt_cur_extra = 0; axt_cur_skipped = 0; axt_cur_asserts = 0;
        axt_reason[0] = 0; axt_skip_reason[0] = 0;
#ifdef AXT_NO_SCRATCH
        axt_dir = 0;
        c->fn();
        axt_leak_check();
        if (axt_syscall0(AX_SYS_getpid) != axt_runner_pid) {   /* a forked child returned from the test body */
            struct axt_buf e = { .n = 0 };
            axt_bputs(&e, "not ok "); axt_bputl(&e, num); axt_bputs(&e, " "); axt_bputs(&e, c->name);
            axt_bputs(&e, " # forked child returned into the runner (use axt_spawn); child exits 1");
            axt_bflush(&e); axt_exit(1);
        }
#else
        /* private dir: <root>/t<num> */
        struct axt_buf d = { .n = 0 };
        axt_bputs(&d, axt_scratch_root); axt_bputs(&d, "/t"); axt_bputl(&d, num);
        int i; for (i = 0; i < d.n; i++) axt_dir_buf[i] = d.b[i];
        axt_dir_buf[i] = 0;
        axt_dir = axt_dir_buf;
        long r = axt_syscall2(AX_SYS_mkdir, (long)axt_dir, 0700);
        if (r != 0) axt_record_fail(__FILE__, __LINE__, "runner cannot create axt_dir", r, 0, 1);
        else {
            c->fn();
            axt_leak_check();
            if (axt_syscall0(AX_SYS_getpid) != axt_runner_pid) {   /* a forked child returned from the test body */
                struct axt_buf e = { .n = 0 };
                axt_bputs(&e, "not ok "); axt_bputl(&e, num); axt_bputs(&e, " "); axt_bputs(&e, c->name);
                axt_bputs(&e, " # forked child returned into the runner (use axt_spawn); child exits 1");
                axt_bflush(&e); axt_exit(1);
            }
            long rr = axt_syscall1(AX_SYS_rmdir, (long)axt_dir);
            if (rr != 0 && !axt_cur_failed) axt_record_fail(__FILE__, __LINE__, "left files in axt_dir (rmdir failed)", rr, 0, 1);
            else if (rr != 0) axt_cur_extra++;
        }
#endif
        axt_report(num, c->name);
    }
#ifndef AXT_NO_SCRATCH
    if (made_root && axt_syscall1(AX_SYS_rmdir, (long)axt_scratch_root) != 0) {
        axt_puts("# warning: scratch root not removable (leftover from a failed test)");
    }
#endif
    struct axt_buf o = { .n = 0 };
    axt_bputs(&o, "SUMMARY pass="); axt_bputl(&o, axt_npass);
    axt_bputs(&o, " fail="); axt_bputl(&o, axt_nfail);
    axt_bputs(&o, " skip="); axt_bputl(&o, axt_nskip);
    axt_bflush(&o);
    axt_exit(axt_nfail == 0 ? 0 : 1);
}

__asm__(".text\n.globl _start\n.type _start,@function\n_start:\n"
        "  xor %ebp,%ebp\n  mov %rsp,%rdi\n  and $-16,%rsp\n  call axt_start\n  ud2\n");

#endif /* AXT_H */
