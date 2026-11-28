/* SPDX-License-Identifier: MIT */
/* Host unit test for kernel/syscall pure logic. Prints AXV-TEST markers. HOST-TESTED only. */
#include <sys/prctl.h>
#include <ax/random.h>   /* the real L16 header (T020) */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <ax/syscall_dispatch.h>

static int pass, fail;
static void check(const char *name, int ok)
{
    printf("AXV-TEST %s syscall.%s\n", ok ? "PASS" : "FAIL", name);
    ok ? pass++ : fail++;
}

/* fake user memory: pages [0x10000,0x12000) mapped, rest faults */
static uint8_t um[0x2000];
#define UBASE 0x10000ULL
static int mapped(uint64_t a, size_t n) { return a >= UBASE && a + n <= UBASE + sizeof um; }
static int cp_calls, cp_faults;   /* arch copy op entered / faulted: tells a range-check EFAULT from a fault inside the copy */
static int fcfu(void *d, uint64_t s, size_t n) { cp_calls++; if (!mapped(s, n)) cp_faults++; if (!mapped(s, n)) return -AX_EFAULT; memcpy(d, um + (s - UBASE), n); return 0; }
static int fctu(uint64_t d, const void *s, size_t n) { cp_calls++; if (!mapped(d, n)) cp_faults++; if (!mapped(d, n)) return -AX_EFAULT; memcpy(um + (d - UBASE), s, n); return 0; }
static char conout[8192]; static size_t conlen;
static int64_t cwrite(const void *b, size_t n) { memcpy(conout + conlen, b, n); conlen += n; return (int64_t)n; }
static int64_t gp(void) { return 42; }
static int unk_calls; static uint64_t unk_last;
static void unk(uint64_t nr) { unk_calls++; unk_last = nr; }
static int exited = -1, exited_whole = -1;
static void ex(int st, int w) { exited = st; exited_whole = w; }
static int64_t cread(void *b, size_t n) { size_t k = n < 3 ? n : 3; memcpy(b, "abc", k); return (int64_t)k; }

static uint64_t fsb; static int mpcalls;
static int sfs(uint64_t b) { fsb = b; return 0; }
static uint64_t gfs(void) { return fsb; }
static int64_t b_wait4(int64_t pid, int *st, uint64_t o) { (void)o; if (pid == 99) return -AX_ECHILD; *st = 0x0300; return 7; }
static int64_t b_mprotect(uint64_t a, uint64_t l, uint64_t p) { (void)a; (void)l; (void)p; mpcalls++; return 0; }
static int64_t b_fstat(int64_t fd, void *k, size_t n) { if (fd != 1) return -AX_EBADF; memset(k, 0xAB, 8); return (int64_t)(n * 0); }
/* fake of L16's ax_rng_getrandom contract (kernel/include/ax/random.h): seeded / unseeded, call log; the REAL one is tested below */
static int rng_seeded = 1, rng_calls, rng_fail_after = -1; static size_t rng_maxn; static unsigned rng_last_flags; static size_t rng_sizes[16];
static long b_rand(void *b, size_t n, unsigned fl)
{
    if (rng_calls < 16) rng_sizes[rng_calls] = n;
    rng_calls++; rng_last_flags = fl; if (n > rng_maxn) rng_maxn = n;
    if (n > AX_RNG_GETRANDOM_MAX || (!b && n)) return -AX_EINVAL;
    if (rng_fail_after >= 0 && rng_calls > rng_fail_after) return -AX_EAGAIN;
    if (rng_seeded) { memset(b, 0x5A, n); return (long)n; }
    if (fl & AX_RNG_INSECURE) { memset(b, 0xA5, n); return (long)n; }   /* best effort, not secure */
    return -AX_EAGAIN;
}
static long b_rand_short(void *b, size_t n, unsigned fl) { (void)fl; memset(b, 0x11, n); return (long)n - 1; }
static int64_t b_readlink(int64_t d, const char *p, char *b, size_t n) { (void)d; (void)n; if (strcmp(p, "/proc/self/exe")) return -AX_ENOENT; memcpy(b, "/bin/sh", 7); return 7; }
static int64_t b_openat(int64_t d, const char *p, uint64_t f, uint64_t m) { (void)f; (void)m; return d == 5 ? 100 + (int64_t)strlen(p) : -AX_ENOENT; }
static int64_t b_tid(uint64_t u) { (void)u; return 1234; }
static int pi_calls; static uint32_t pi_after; static uint64_t pi_buf, pi_bytes;
static int64_t b_procinfo(uint32_t a, uint64_t b, uint64_t n, uint64_t fl) { (void)fl; pi_calls++; pi_after = a; pi_buf = b; pi_bytes = n; return 3; }
static int closed[4], nclosed;
static int64_t b_fdclose(int64_t fd) { closed[nclosed++ & 3] = (int)fd; return 0; }
static int64_t b_pipe2(int k[2], uint64_t fl) { if (fl & AX_O_NONBLOCK) return -AX_EMFILE; k[0] = 3; k[1] = 4; return 0; }
static uint64_t d3_flags; static int64_t b_dup3(int64_t o, int64_t n, uint64_t fl) { (void)o; d3_flags = fl; return n; }
static int64_t b_dup2(int64_t o, int64_t n) { (void)o; return n + 1000; }
static uint64_t rec[8]; static char recpath[64]; static const ax_syscall_frame_t *recframe;
static int64_t r_brk(uint64_t a) { rec[0] = a; return 0x600000; }
static int64_t r_mmap(uint64_t a, uint64_t l, uint64_t p, uint64_t fl, int64_t fd, uint64_t o) { rec[0] = a; rec[1] = l; rec[2] = p; rec[3] = fl; rec[4] = (uint64_t)fd; rec[5] = o; return 0x7000; }
static int64_t r_close(int64_t fd) { rec[0] = (uint64_t)fd; return 0; }
static int64_t r_dup(int64_t fd) { return fd + 100; }
static int64_t r_open(const char *p, uint64_t fl, uint64_t m) { strncpy(recpath, p, 63); rec[0] = fl; rec[1] = m; return 9; }
static int64_t r_exec(const char *p, uint64_t av, uint64_t ev, const ax_syscall_frame_t *f) { strncpy(recpath, p, 63); rec[0] = av; rec[1] = ev; recframe = f; return 0; }
static int64_t r_fork(const ax_syscall_frame_t *f) { recframe = f; return 55; }
static int sd_how = -1, sd_status = -1, sd_calls;
static int64_t b_shutdown(int how, int st) { sd_how = how; sd_status = st; sd_calls++; return 0; }
static int64_t fdw_last_fd = -1; static size_t fdw_len; static char fdw_buf[8192];
static int64_t b_fdwrite(int64_t fd, const void *k, size_t n) { fdw_last_fd = fd; fdw_len += n; if (n && n <= sizeof fdw_buf) memcpy(fdw_buf, k, n); return fd == 77 ? (int64_t)n + 5 /* lying backend */ : (int64_t)n; }
static int64_t b_fdread(int64_t fd, void *k, size_t n) { if (fd != 6) return -AX_EBADF; size_t c = n < 10 ? n : 10; memset(k, 'r', c); return (int64_t)c; }
static int64_t b_lseek(int64_t fd, int64_t off, int wh) { return fd == 6 ? off * 10 + wh : -AX_EBADF; }
static int64_t b_getdents(int64_t fd, void *k, size_t n) { if (fd != 6) return -AX_EBADF; if (n < 24) return -AX_EINVAL; memset(k, 'd', 24); return 24; }
static int64_t b_getdents_lie(int64_t fd, void *k, size_t n) { (void)fd; (void)k; return (int64_t)n + 1; }
static char mkpath[64]; static uint64_t mkmode;
static int64_t b_mkdir(const char *p, uint64_t m) { strncpy(mkpath, p, 63); mkmode = m; return 0; }
static ax_syscall_ops_t ops = { .arch_copy_from_user = fcfu, .arch_copy_to_user = fctu, .unknown_syscall = unk,
    .console_write = cwrite, .console_read = cread, .getpid = gp, .exit = ex,
    .wait4 = b_wait4, .mprotect = b_mprotect, .fstat = b_fstat, .random_fill = b_rand, .readlinkat = b_readlink,
    .openat = b_openat, .set_fs_base = sfs, .get_fs_base = gfs, .set_tid_address = b_tid, .procinfo = b_procinfo, .shutdown = b_shutdown,
    .pipe2 = b_pipe2, .fd_close = b_fdclose, .dup2 = b_dup2 };
static uint64_t fc_cmd, fc_arg; static int64_t fc_fd;
static int64_t b_fcntl(int64_t fd, uint32_t c, uint64_t a) { fc_fd = fd; fc_cmd = c; fc_arg = a; return 42; }
static int64_t b_getid(int w) { return 1000 + w; }
static uint64_t um_mask; static int64_t b_umask(uint64_t m) { um_mask = m; return 022; }
static uint64_t su_id; static int64_t b_setuid(uint64_t u) { su_id = u; return 0; }
static int sa_calls; static int64_t sa_dirfd; static char sa_path[64]; static int sa_flags;
static int64_t b_fstatat(int64_t d, const char *p, void *k, size_t n, int fl) { sa_calls++; sa_dirfd = d; strncpy(sa_path, p, 63); sa_flags = fl; if (n != AX_STAT_SIZE) return -AX_EINVAL; memset(k, 's', n); return 0; }
static int64_t b_getcwd(char *k, size_t n) { if (n < 5) return -AX_ERANGE; memcpy(k, "/usr", 5); return 5; }
static int64_t b_getcwd_lie(char *k, size_t n) { (void)k; return (int64_t)n + 1; }
static int64_t b_getcwd_zero(char *k, size_t n) { (void)k; (void)n; return 0; }
static char cd_path[64]; static int64_t b_chdir(const char *p) { strncpy(cd_path, p, 63); return strcmp(p, "/nodir") ? 0 : -AX_ENOENT; }
static const ax_syscall_frame_t *vf_frame; static int vf_calls;
static int64_t b_vfork_fork(const ax_syscall_frame_t *f) { vf_frame = f; vf_calls++; return 77; }
static ax_sysret_t call4(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{ ax_syscall_frame_t f; memset(&f, 0, sizeof f); f.nr = nr; f.arg[0] = a0; f.arg[1] = a1; f.arg[2] = a2; f.arg[3] = a3; return ax_syscall_dispatch(&f); }
static uint64_t io_cmd, io_kb_val; static int64_t io_fd; static int io_calls; static uint8_t io_in[64]; static int64_t io_ret;
static void *io_kbuf;
static int64_t b_ioctl(int64_t fd, uint64_t cmd, void *kbuf)
{
    io_calls++; io_fd = fd; io_cmd = cmd; io_kbuf = kbuf; io_kb_val = (uint64_t)(uintptr_t)kbuf;
    if (io_ret) return io_ret;
    if (kbuf && (cmd == AX_TCGETS || cmd == AX_TIOCGWINSZ || cmd == AX_TIOCGPGRP || cmd == AX_FIONREAD || cmd == AX_TIOCGSID || cmd == 0x802c542aU || cmd == 0x80086601U)) {
        size_t n = cmd == AX_TCGETS ? 36 : cmd == AX_TIOCGWINSZ ? 8 : cmd == 0x802c542aU ? 44 : cmd == 0x80086601U ? 8 : 4;
        memset(kbuf, 'T', n);
    } else if (kbuf && (cmd == AX_TCSETS || cmd == AX_TIOCSWINSZ || cmd == AX_TIOCSPGRP || cmd == 0x40047211U || cmd == AX_FIONBIO || cmd == AX_TIOCSTI || cmd == AX_TIOCPKT)) {
        size_t n = cmd == AX_TCSETS ? 36 : cmd == AX_TIOCSWINSZ ? 8 : cmd == AX_TIOCSTI ? 1 : 4; memcpy(io_in, kbuf, n);
    }
    if (kbuf && cmd == ((2U << 30) | (4096U << 16) | 0x7700)) ((uint8_t *)kbuf)[4095] = 'Z';   /* proves the FULL 4096-byte staging buffer reached the op */
    return cmd == AX_FIONREAD ? 7 : 0;
}
static ax_sysret_t dummy(const ax_syscall_frame_t *f) { (void)f; return 0; }

/* ---- final result guard (c1): fakes that return a configurable code ---- */
static int64_t g_ret;
static int64_t gf_wait4(int64_t pid, int *st, uint64_t o) { (void)pid; (void)st; (void)o; return g_ret; }
static int64_t gf_ioctl(int64_t fd, uint64_t cmd, void *kb) { (void)fd; (void)cmd; (void)kb; return g_ret; }
static int64_t gf_fdread(int64_t fd, void *k, size_t n) { (void)fd; (void)k; (void)n; return g_ret; }
static long gf_rng(void *b, size_t n, unsigned fl) { (void)b; (void)n; (void)fl; return (long)g_ret; }
/* LABELLED COPY of W11's final guard as described by W11 (kernel/proc, agent/L05-W11-sig1; described, not diffed against the
 * code: proc.h is not in main): restart codes -512,-513,-514,-516 -> -EINTR; every other value in [-4095,-512] (incl. -515) -> -EINVAL;
 * everything else unchanged. To be diffed against the real function when proc lands. */
static int64_t w11_final_guard(int64_t r)
{
    if (r == -512 || r == -513 || r == -514 || r == -516) return -AX_EINTR;
    if (r >= -4095 && r <= -512) return -AX_EINVAL;
    return r;
}
/* ---- c3: process group / session fakes (record the exact ids the backend sees) ---- */
static int pg_calls; static int64_t pg_a, pg_b, pg_ret;
static int64_t f_setpgid(int64_t pid, int64_t pgid) { pg_calls++; pg_a = pid; pg_b = pgid; return pg_ret; }
static int64_t f_getpgid(int64_t pid) { pg_calls++; pg_a = pid; return pg_ret; }
static int64_t f_getpgrp(void) { pg_calls++; return pg_ret; }
static int64_t f_setsid(void) { pg_calls++; return pg_ret; }
static int64_t f_getsid(int64_t pid) { pg_calls++; pg_a = pid; return pg_ret; }
/* ---- c4: kill/tkill/tgkill fakes ---- */
static int k_calls; static int64_t k_a, k_b, k_c, k_ret;
static int64_t f_kill(int64_t pid, int64_t sig) { k_calls++; k_a = pid; k_b = sig; return k_ret; }
static int64_t f_tkill(int64_t tid, int64_t sig) { k_calls++; k_a = tid; k_b = sig; return k_ret; }
static int64_t f_tgkill(int64_t tgid, int64_t tid, int64_t sig) { k_calls++; k_a = tgid; k_b = tid; k_c = sig; return k_ret; }
/* ---- c5: staged rt_sigaction / rt_sigprocmask backends ----
 * LABELLED COPY of W11's definition: agent/L05-W11-sig1 eca667e7, kernel/include/ax/proc.h line 85:
 *   struct ax_proc_sigact { uint64_t handler, flags, restorer, mask; };
 * and the prototypes at lines 349-350 (ax_proc_sys_rt_sigaction / ax_proc_sys_rt_sigprocmask). To be replaced by the real header
 * when proc.h is in main; until then a drift is caught when both merge (static asserts below + the typed assignment). */
struct ax_proc_sigact { uint64_t handler, flags, restorer, mask; };
_Static_assert(sizeof(struct ax_proc_sigact) == 32, "Linux sigaction for rt_sigaction is 32 bytes");
_Static_assert(offsetof(struct ax_proc_sigact, handler) == 0 && offsetof(struct ax_proc_sigact, flags) == 8 &&
               offsetof(struct ax_proc_sigact, restorer) == 16 && offsetof(struct ax_proc_sigact, mask) == 24, "layout the dispatcher stages");
typedef int64_t (*w11_rt_sigaction_t)(int64_t, const struct ax_proc_sigact *, struct ax_proc_sigact *, uint64_t);
typedef int64_t (*w11_rt_sigprocmask_t)(int64_t, const uint64_t *, uint64_t *, uint64_t);
static int sa_calls; static int64_t sa_sig, sa_ret; static uint64_t sa_size; static int sa_new_null, sa_old_null; static struct ax_proc_sigact sa_seen, sa_store[65];
static int64_t b_sigaction(int64_t sig, const struct ax_proc_sigact *kn, struct ax_proc_sigact *ko, uint64_t sz)
{
    sa_calls++; sa_sig = sig; sa_size = sz; sa_new_null = kn == NULL; sa_old_null = ko == NULL;
    if (kn) sa_seen = *kn;
    if (sa_ret) { if (ko) memset(ko, 0xEE, sizeof *ko); return sa_ret; }
    if (ko) *ko = sa_store[sig];
    if (kn) sa_store[sig] = *kn;
    return 0;
}
static int sm_calls; static int64_t sm_how, sm_ret; static uint64_t sm_size, sm_set_seen, sm_mask = 0x00000000000000F0ULL; static int sm_set_null, sm_old_null;
static int64_t b_sigprocmask(int64_t how, const uint64_t *ks, uint64_t *ko, uint64_t sz)
{
    sm_calls++; sm_how = how; sm_size = sz; sm_set_null = ks == NULL; sm_old_null = ko == NULL;
    if (ks) sm_set_seen = *ks;
    if (sm_ret) { if (ko) *ko = 0xDEADBEEFULL; return sm_ret; }
    if (ko) *ko = sm_mask;
    if (ks) sm_mask = how == 0 ? sm_mask | *ks : how == 1 ? sm_mask & ~*ks : *ks;
    return 0;
}
/* ---- c6: rt_sigsuspend fake ---- */
static int ss_calls; static uint64_t ss_mask_seen, ss_size; static int64_t ss_ret = -AX_EINTR; static int ss_null;
static int64_t b_sigsuspend(const uint64_t *km, uint64_t sz) { ss_calls++; ss_null = km == NULL; ss_size = sz; if (km) ss_mask_seen = *km; return ss_ret; }

static ax_sysret_t call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2)
{
    ax_syscall_frame_t f; memset(&f, 0, sizeof f);
    f.nr = nr; f.arg[0] = a0; f.arg[1] = a1; f.arg[2] = a2;
    return ax_syscall_dispatch(&f);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);   /* a FAIL line must reach the log even if a later ASan abort kills the process (mutants die by name) */
    prctl(PR_SET_DUMPABLE, 0);   /* no core dumps from a crashing host test (L05 rule) */
    printf("AXV-TEST BEGIN syscall\n");
    ax_syscall_init(&ops);

    /* (1) 64-bit nr must not alias after narrowing */
    uint64_t bad[] = { 0x100000001ULL, 1ULL << 32, UINT64_MAX, 512, 4095, 8192, 0x100000000ULL + 4096 };
    int ok = 1;
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        if (call(bad[i], 1, UBASE, 1) != -AX_ENOSYS) { ok = 0; printf("# nr=%llx not ENOSYS\n", (unsigned long long)bad[i]); }
        if (ax_syscall_lookup(bad[i])) ok = 0;
    }
    /* the shared range predicate itself at every edge, FIRST in the run so a broken predicate fails by name before any copy can abort under ASan
       (L04's host test checks the same header; these kill boundary mutants in THIS suite) */
      check("range_min_minus1_rejected", !ax_user_range_ok(0xFFFFULL, 1));
      check("range_min_accepted", ax_user_range_ok(0x10000ULL, 1));
      check("range_max_minus1_len1_accepted", ax_user_range_ok(0x00007FFFFFFFF000ULL - 1, 1));
      check("range_max_len1_rejected", !ax_user_range_ok(0x00007FFFFFFFF000ULL, 1));
      check("range_max_len0_accepted_top_len0_accepted_past_top_len0_rejected", ax_user_range_ok(0x00007FFFFFFFF000ULL, 0) && ax_user_range_ok(0x0000800000000000ULL, 0) && !ax_user_range_ok(0x0000800000000001ULL, 0));
      check("range_len_overflow_rejected_by_name", !ax_user_range_ok(0x400000ULL, ~0ULL) && !ax_user_range_ok(0x400000ULL, 1ULL << 63) && !ax_user_range_ok(0x7FFFFFFFE000ULL, 0x1001ULL) && !ax_user_range_ok(~0ULL - 7, 16));
    check("out_of_range_nr_is_enosys", ok);
    check("nr_0x100000001_does_not_alias_write", call(0x100000001ULL, 1, UBASE, 1) == -AX_ENOSYS && conlen == 0);
    /* hole inside the Linux range (300): ENOSYS, hook fires once. Reserved/out-of-range nrs are ENOSYS without a hook call (no per-nr slot). */
    int c = unk_calls;
    check("hole_nr_enosys", call(300, 0, 0, 0) == -AX_ENOSYS && call(300, 0, 0, 0) == -AX_ENOSYS);
    check("hook_once_per_hole_nr", unk_calls == c + 1 && unk_last == 300);
    c = unk_calls; call(512, 0, 0, 0); call(UINT64_MAX, 0, 0, 0);
    check("reserved_nr_no_hook", unk_calls == c);
    check("unimplemented_linux_nr_enosys", call(AX_SYS_rename, 0,0,0) == -AX_ENOSYS);
    check("native_range_hole_enosys", call(AX_SYS_NATIVE_FIRST + 1, 0,0,0) == -AX_ENOSYS);

    /* register */
    ax_syscall_entry_t e = { dummy, "x", 0, 0 };
    check("register_occupied_eexist", ax_syscall_register(AX_SYS_write, &e) == -AX_EEXIST);
    check("register_bad_nr_einval", ax_syscall_register(600, &e) == -AX_EINVAL && ax_syscall_register(1ULL << 32, &e) == -AX_EINVAL);

    /* write */
    memcpy(um, "hello", 5);
    check("write_ok", call(AX_SYS_write, 1, UBASE, 5) == 5 && memcmp(conout, "hello", 5) == 0);
    check("write_badfd", call(AX_SYS_write, 7, UBASE, 5) == -AX_EBADF);
    check("write_unmapped_efault", call(AX_SYS_write, 1, 0x5000, 4) == -AX_EFAULT);
    check("write_wrap_efault", call(AX_SYS_write, 1, AX_USER_TOP - 1, 2) == -AX_EFAULT);
    check("write_kernel_ptr_efault", call(AX_SYS_write, 1, 0xFFFF800000000000ULL, 1) == -AX_EFAULT);
    check("write_zero_len", call(AX_SYS_write, 1, UBASE, 0) == 0);
    /* big write across chunk boundary, partly past mapped end */
    memset(um, 'z', sizeof um); conlen = 0;
    check("write_straddles_end_returns_partial", call(AX_SYS_write, 1, UBASE + 0x1000, 0x2000) == 0x1000 && conlen == 0x1000);

    /* read */
    check("read_ok", call(AX_SYS_read, 0, UBASE, 10) == 3 && memcmp(um, "abc", 3) == 0);
    check("read_efault", call(AX_SYS_read, 0, 0x5000, 3) == -AX_EFAULT);

    /* misc */
    check("getpid", call(AX_SYS_getpid, 0, 0, 0) == 42);
    call(AX_SYS_exit, 0x1ff, 0, 0);
    check("exit_masks_status", exited == 0xff && exited_whole == 0);
    call(AX_SYS_exit_group, 3, 0, 0);
    check("exit_group_whole", exited == 3 && exited_whole == 1);
    check("open_without_backend_enosys", call(AX_SYS_open, UBASE, 0, 0) == -AX_ENOSYS);
    check("fork_without_backend_enosys", call(AX_SYS_fork, 0, 0, 0) == -AX_ENOSYS);

    /* strncpy_from_user */
    char k[16];
    memset(um, 0, sizeof um);
    memcpy(um + 0x1000 - 3, "abc", 3);                     /* "abc" ends exactly at page end, next byte is 0 */
    check("strncpy_ok", ax_strncpy_from_user(k, UBASE + 0x1000 - 3, 16) == 3);
    memset(um + 0x1000 - 3, 'q', 3); memset(um + 0x1000, 'q', 0x1000);
    check("strncpy_too_long", ax_strncpy_from_user(k, UBASE + 0x1000 - 3, 16) == -AX_ENAMETOOLONG);
    memcpy(um + 0x2000 - 2, "hi", 2);                       /* ends at mapped end, no NUL, next page unmapped */
    check("strncpy_runs_off_map_efault", ax_strncpy_from_user(k, UBASE + 0x2000 - 2, 16) == -AX_EFAULT);
    um[0x2000 - 3] = 0;
    check("strncpy_nul_before_unmapped_ok", ax_strncpy_from_user(k, UBASE + 0x2000 - 3, 16) == 0);
    check("strncpy_max0", ax_strncpy_from_user(k, UBASE, 0) == -AX_ENAMETOOLONG);

    /* rev 2 handlers */
    ax_sysret_t r;
    memset(um, 0, sizeof um);
    check("ioctl_tcgets_console", call(AX_SYS_ioctl, 1, AX_TCGETS, UBASE) == 0 && (um[12] & 0x0A) == 0x0A /* ICANON|ECHO */);
    check("ioctl_winsz_default", call(AX_SYS_ioctl, 1, AX_TIOCGWINSZ, UBASE + 64) == 0 && um[64] == 25 && um[66] == 80);
    check("ioctl_unbound_fd9_ebadf", call(AX_SYS_ioctl, 9, AX_TCGETS, UBASE) == -AX_EBADF);
    check("ioctl_tcgets_efault", call(AX_SYS_ioctl, 1, AX_TCGETS, 0x5000) == -AX_EFAULT);
    check("arch_prctl_set_get_fs", call(AX_SYS_arch_prctl, AX_ARCH_SET_FS, 0x7000, 0) == 0 && fsb == 0x7000
          && call(AX_SYS_arch_prctl, AX_ARCH_GET_FS, UBASE + 128, 0) == 0 && um[128] == 0 && um[129] == 0x70);
    check("arch_prctl_kernel_base_eperm", call(AX_SYS_arch_prctl, AX_ARCH_SET_FS, 0xFFFF800000000000ULL, 0) == -AX_EPERM);
    check("arch_prctl_unknown_einval", call(AX_SYS_arch_prctl, 0x1001, 0, 0) == -AX_EINVAL);
    check("set_tid_address", call(AX_SYS_set_tid_address, UBASE, 0, 0) == 1234 && call(AX_SYS_set_tid_address, AX_USER_TOP, 0, 0) == -AX_EFAULT);
    check("mprotect_unaligned_einval", call(AX_SYS_mprotect, UBASE + 1, 4096, 1) == -AX_EINVAL && mpcalls == 0);
    check("mprotect_ok", call(AX_SYS_mprotect, UBASE, 4096, 1) == 0 && mpcalls == 1);
    check("munmap_noop_backend_enosys", call(AX_SYS_munmap, UBASE, 4096, 0) == -AX_ENOSYS);
    check("getrandom_fills", call(AX_SYS_getrandom, UBASE, 600, 0) == 600 && um[0] == 0x5A && um[599] == 0x5A && um[600] == 0);
    check("getrandom_badflags", call(AX_SYS_getrandom, UBASE, 4, 0x80) == -AX_EINVAL);
    check("getrandom_efault", call(AX_SYS_getrandom, 0x5000, 4, 0) == -AX_EFAULT);
    memcpy(um + 512, "/proc/self/exe", 15);
    { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_readlinkat; g.arg[0] = (uint64_t)(int64_t)AX_AT_FDCWD; g.arg[1] = UBASE + 512; g.arg[2] = UBASE + 1024; g.arg[3] = 64;
      r = ax_syscall_dispatch(&g); check("readlinkat_real", r == 7 && memcmp(um + 1024, "/bin/sh", 7) == 0);
      g.arg[3] = 0; check("readlinkat_zero_bufsiz_einval", ax_syscall_dispatch(&g) == -AX_EINVAL); }
    { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_openat; g.arg[0] = 5; g.arg[1] = UBASE + 512;
      check("openat_dirfd_forwarded", ax_syscall_dispatch(&g) == 114); g.arg[0] = (uint64_t)(uint32_t)-100; g.arg[1] = UBASE + 4000;
      /* 0 bytes at UBASE+4000.. -> empty string */ memset(um + 4000, 0, 8); check("openat_empty_path_enoent", ax_syscall_dispatch(&g) == -AX_ENOENT); }
    memset(um, 0xFF, 6 * 65);
    check("uname", call(AX_SYS_uname, UBASE, 0, 0) == 0 && strcmp((char *)um, "Axiovarn") == 0 && strcmp((char *)um + 4 * 65, "x86_64") == 0 && um[8] == 0 && um[5 * 65] == 0);
    check("fstat_ok", call(AX_SYS_fstat, 1, UBASE + 2048, 0) == 0 && um[2048] == 0xAB && um[2048 + 143] == 0);
    check("fstat_badfd", call(AX_SYS_fstat, 4, UBASE + 2048, 0) == -AX_EBADF);
    check("fstat_efault_before_backend", call(AX_SYS_fstat, 1, 0x5000, 0) == -AX_EFAULT);
    memset(um, 0xFF, 64);
    { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_rt_sigaction; g.arg[0] = 2; g.arg[2] = UBASE; g.arg[3] = 8;
      check("sigaction_stub_accepts_and_zeroes_old", ax_syscall_dispatch(&g) == 0 && um[0] == 0 && um[31] == 0 && um[32] == 0xFF);
      g.arg[0] = 9; g.arg[1] = UBASE + 100; check("sigaction_sigkill_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
      g.arg[0] = 2; g.arg[3] = 4; check("sigaction_bad_sigsetsize", ax_syscall_dispatch(&g) == -AX_EINVAL);
      memset(&g, 0, sizeof g); g.nr = AX_SYS_rt_sigprocmask; g.arg[0] = 3; g.arg[1] = UBASE + 100; g.arg[3] = 8;
      check("sigprocmask_bad_how", ax_syscall_dispatch(&g) == -AX_EINVAL); g.arg[0] = 0; g.arg[2] = UBASE + 200;
      check("sigprocmask_stub_ok", ax_syscall_dispatch(&g) == 0); }
    { int ws = 0; (void)ws; memset(um, 0xFF, 16);
      ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_wait4; g.arg[0] = (uint64_t)-1; g.arg[1] = UBASE;
      check("wait4_copies_status", ax_syscall_dispatch(&g) == 7 && um[0] == 0 && um[1] == 3);
      g.arg[0] = 99; check("wait4_echild_no_copy", ax_syscall_dispatch(&g) == -AX_ECHILD);
      g.arg[0] = (uint64_t)-1; g.arg[1] = 0x5000; check("wait4_efault_before_wait", ax_syscall_dispatch(&g) == -AX_EFAULT); }
    { /* writev: two iovecs, then bad ones */
      uint64_t iov[4] = { UBASE + 3000, 3, UBASE + 3100, 4 }; conlen = 0;
      memcpy(um + 3000, "abc", 3); memcpy(um + 3100, "defg", 4); memcpy(um + 3200, iov, sizeof iov);
      check("writev_ok", call(AX_SYS_writev, 1, UBASE + 3200, 2) == 7 && memcmp(conout, "abcdefg", 7) == 0);
      check("writev_badfd", call(AX_SYS_writev, 5, UBASE + 3200, 2) == -AX_EBADF);
      check("writev_cnt_too_big", call(AX_SYS_writev, 1, UBASE + 3200, 1025) == -AX_EINVAL);
      check("writev_iovec_array_efault", call(AX_SYS_writev, 1, 0x5000, 2) == -AX_EFAULT);
      check("writev_zero_cnt", call(AX_SYS_writev, 1, UBASE, 0) == 0);
      uint64_t bad[4] = { UBASE + 3000, 3, 0x5000, 4 }; conlen = 0; memcpy(um + 3300, bad, sizeof bad);
      check("writev_second_iov_faults_returns_partial", call(AX_SYS_writev, 1, UBASE + 3300, 2) == 3 && conlen == 3);
      uint64_t huge[2] = { UBASE, (uint64_t)INT64_MAX }; memcpy(um + 3400, huge, sizeof huge);
      check("writev_len_beyond_user_top_efault", call(AX_SYS_writev, 1, UBASE + 3400, 1) == -AX_EFAULT);
    }
    { uint64_t zv[6] = { 0x5000, 0, UBASE + 3000, 3, UBASE, 0 }; conlen = 0; memcpy(um + 3500, zv, sizeof zv);
      check("writev_zero_length_entries_skipped_even_with_bad_base", call(AX_SYS_writev, 1, UBASE + 3500, 3) == 3 && conlen == 3);
      uint64_t first_bad[2] = { 0x5000, 4 }; memcpy(um + 3600, first_bad, sizeof first_bad);
      check("writev_first_iov_bad_efault", call(AX_SYS_writev, 1, UBASE + 3600, 1) == -AX_EFAULT);
      uint64_t two_big[4] = { UBASE, 0x4000000000000000ULL, UBASE, 0x4000000000000000ULL }; memcpy(um + 3700, two_big, sizeof two_big);
      check("writev_huge_lengths_efault_no_overflow", call(AX_SYS_writev, 1, UBASE + 3700, 2) == -AX_EFAULT); }
    check("unlink_without_backend_enosys", call(AX_SYS_unlink, UBASE, 0, 0) == -AX_ENOSYS);
    { const ax_syscall_entry_t *pe = ax_syscall_lookup(4096);
      check("procinfo_slot_registered_native", pe && pe->name && strcmp(pe->name, "ax_procinfo") == 0 && (pe->flags & AX_SCF_NATIVE));
      ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = 4096; g.arg[0] = 7; g.arg[1] = UBASE; g.arg[2] = 160;
      check("procinfo_4096_dispatches", ax_syscall_dispatch(&g) == 3 && pi_calls == 1 && pi_after == 7 && pi_buf == UBASE && pi_bytes == 160);
      g.nr = 4097; check("procinfo_4097_enosys", ax_syscall_dispatch(&g) == -AX_ENOSYS && pi_calls == 1);
      g.nr = 4095; check("procinfo_4095_enosys", ax_syscall_dispatch(&g) == -AX_ENOSYS && pi_calls == 1);
      g.nr = 4096; g.arg[3] = 1; check("procinfo_bad_flags_einval_no_backend_call", ax_syscall_dispatch(&g) == -AX_EINVAL && pi_calls == 1);
      g.arg[3] = 0; g.arg[0] = 0x100000000ULL; check("procinfo_after_pid_over_u32_einval", ax_syscall_dispatch(&g) == -AX_EINVAL && pi_calls == 1);
      g.arg[0] = 0; g.arg[1] = AX_USER_TOP - 8; g.arg[2] = 80; check("procinfo_range_efault_no_backend_call", ax_syscall_dispatch(&g) == -AX_EFAULT && pi_calls == 1);
      g.arg[1] = UBASE; g.arg[2] = 80; g.nr = 4096 + (1ULL << 32); check("procinfo_64bit_alias_enosys", ax_syscall_dispatch(&g) == -AX_ENOSYS && pi_calls == 1);
      ax_syscall_ops_t none = ops; none.procinfo = NULL; ax_syscall_init(&none);
      g.nr = 4096; check("procinfo_no_backend_enosys", ax_syscall_dispatch(&g) == -AX_ENOSYS);
      ax_syscall_init(&ops); }
    { memset(um, 0xEE, 16);
      check("pipe_ok_writes_two_fds", call(AX_SYS_pipe, UBASE, 0, 0) == 0 && um[0] == 3 && um[4] == 4);
      check("pipe2_ok_cloexec", call(AX_SYS_pipe2, UBASE + 8, AX_O_CLOEXEC, 0) == 0);
      check("pipe2_bad_flags_einval", call(AX_SYS_pipe2, UBASE, 0x1, 0) == -AX_EINVAL);
      check("pipe2_backend_error_passthrough", call(AX_SYS_pipe2, UBASE, AX_O_NONBLOCK, 0) == -AX_EMFILE);
      check("pipe_range_efault_before_backend", call(AX_SYS_pipe, AX_USER_TOP - 4, 0, 0) == -AX_EFAULT);
      nclosed = 0;
      check("pipe_copy_fault_closes_both_fds", call(AX_SYS_pipe, 0x400000, 0, 0) == -AX_EFAULT && nclosed == 2 && closed[0] == 3 && closed[1] == 4);
      check("dup3_same_fd_einval", call(AX_SYS_dup3, 5, 5, 0) == -AX_EINVAL);
      check("dup3_bad_flags_einval", call(AX_SYS_dup3, 5, 6, 0x1) == -AX_EINVAL);
      check("dup3_no_op_falls_back_to_dup2", call(AX_SYS_dup3, 5, 6, 0) == 1006);
      check("dup3_cloexec_without_op_enosys", call(AX_SYS_dup3, 5, 6, AX_O_CLOEXEC) == -AX_ENOSYS);
      ax_syscall_ops_t with3 = ops; with3.dup3 = b_dup3; ax_syscall_init(&with3);
      check("dup3_backend_gets_flags", call(AX_SYS_dup3, 5, 6, AX_O_CLOEXEC) == 6 && d3_flags == AX_O_CLOEXEC);
      ax_syscall_ops_t nopipe = ops; nopipe.pipe2 = NULL; ax_syscall_init(&nopipe);
      check("pipe_without_backend_enosys", call(AX_SYS_pipe, UBASE, 0, 0) == -AX_ENOSYS);
      ax_syscall_init(&ops); }
    { ax_syscall_ops_t o2 = ops; o2.brk = r_brk; o2.mmap = r_mmap; o2.fd_close = r_close; o2.dup = r_dup;
      o2.open = r_open; o2.execve = r_exec; o2.fork = r_fork; o2.clone = r_fork;
      ax_syscall_ops_t o1 = ops; o1.fd_close = NULL; o1.dup = NULL; o1.dup2 = NULL; ax_syscall_init(&o1);
      check("close_without_backend_ebadf", call(AX_SYS_close, 3, 0, 0) == -AX_EBADF);
      check("dup_without_backend_ebadf", call(AX_SYS_dup, 3, 0, 0) == -AX_EBADF);
      check("dup2_without_backend_ebadf", call(AX_SYS_dup2, 3, 4, 0) == -AX_EBADF);
      ax_syscall_init(&o2);
      check("brk_passthrough", call(AX_SYS_brk, 0x500000, 0, 0) == 0x600000 && rec[0] == 0x500000);
      check("brk_kernel_addr_asks_current_break", call(AX_SYS_brk, AX_USER_TOP + 5, 0, 0) == 0x600000 && rec[0] == 0);
      memset(rec, 0, sizeof rec);
      { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_mmap; g.arg[0] = 0; g.arg[1] = 8192; g.arg[2] = 3; g.arg[3] = 0x22; g.arg[4] = (uint64_t)-1; g.arg[5] = 0;
        check("mmap_passthrough_with_fd_minus1", ax_syscall_dispatch(&g) == 0x7000 && rec[1] == 8192 && rec[2] == 3 && rec[3] == 0x22 && (int64_t)rec[4] == -1);
        g.arg[1] = 0; check("mmap_zero_len_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[1] = 8192;
        /* mmap hint handling (PROBED on the host, see ax_do_mmap): non-FIXED unusable hints are ignored (backend sees 0), FIXED ones fail */
        g.arg[3] = 0x22; g.arg[0] = AX_USER_TOP - 4096; memset(rec, 0, sizeof rec); rec[0] = 99;
        check("mmap_nonfixed_hint_past_top_ignored_backend_sees_0", ax_syscall_dispatch(&g) == 0x7000 && rec[0] == 0);
        g.arg[0] = 0x1000; rec[0] = 99; check("mmap_nonfixed_low_hint_ignored_backend_sees_0", ax_syscall_dispatch(&g) == 0x7000 && rec[0] == 0);
        g.arg[0] = 0x20010800ULL; rec[0] = 99; check("mmap_nonfixed_unaligned_hint_in_range_passed_through", ax_syscall_dispatch(&g) == 0x7000 && rec[0] == 0x20010800ULL);
        g.arg[0] = 0x400000; rec[0] = 99; check("mmap_nonfixed_good_hint_passed_through", ax_syscall_dispatch(&g) == 0x7000 && rec[0] == 0x400000);
        g.arg[3] = 0x32; memset(rec, 0, sizeof rec);
        g.arg[0] = 0x400000; check("mmap_fixed_good_passed_through", ax_syscall_dispatch(&g) == 0x7000 && rec[0] == 0x400000 && rec[3] == 0x32);
        g.arg[0] = 0x1000; check("mmap_fixed_below_min_eperm", ax_syscall_dispatch(&g) == -AX_EPERM);
        g.arg[0] = 0; check("mmap_fixed_addr_0_eperm", ax_syscall_dispatch(&g) == -AX_EPERM);
        g.arg[0] = 0xFFFF800000000000ULL; check("mmap_fixed_kernel_half_enomem", ax_syscall_dispatch(&g) == -AX_ENOMEM);
        g.arg[0] = AX_USER_TOP - 4096; check("mmap_fixed_past_top_enomem", ax_syscall_dispatch(&g) == -AX_ENOMEM);
        g.arg[0] = 0x20010800ULL; check("mmap_fixed_unaligned_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[3] = 0x100022; g.arg[0] = 0x1000; check("mmap_fixed_noreplace_below_min_eperm", ax_syscall_dispatch(&g) == -AX_EPERM);
        /* boundaries of the shared predicate seen through FIXED mmap: MIN = 0x10000 (first valid), MAX = 0x7FFFFFFFF000 (first invalid for len > 0) */
        #define MMAP_FIXED_AT(a, l) ({ g.arg[3] = 0x32; g.arg[0] = (a); g.arg[1] = (l); ax_syscall_dispatch(&g); })
        check("mmap_fixed_at_exactly_min_0x10000_ok", MMAP_FIXED_AT(0x10000ULL, 4096) == 0x7000);
        check("mmap_fixed_just_below_min_0xf000_eperm", MMAP_FIXED_AT(0xF000ULL, 4096) == -AX_EPERM);
        check("mmap_fixed_ending_exactly_at_max_ok", MMAP_FIXED_AT(0x00007FFFFFFFF000ULL - 4096, 4096) == 0x7000);
        check("mmap_fixed_one_byte_past_max_enomem", MMAP_FIXED_AT(0x00007FFFFFFFF000ULL - 4096, 4097) == -AX_ENOMEM);
        check("mmap_fixed_starting_at_max_len1_enomem", MMAP_FIXED_AT(0x00007FFFFFFFF000ULL, 1) == -AX_ENOMEM);
        check("mmap_fixed_len_overflow_enomem", MMAP_FIXED_AT(0x400000ULL, ~0ULL) == -AX_ENOMEM && MMAP_FIXED_AT(0x400000ULL, 1ULL << 63) == -AX_ENOMEM);
        #undef MMAP_FIXED_AT
      }
      check("close_passthrough", call(AX_SYS_close, 9, 0, 0) == 0 && rec[0] == 9);
      check("dup_passthrough", call(AX_SYS_dup, 4, 0, 0) == 104);
      memcpy(um + 3800, "/bin/sh", 8);
      check("open_copies_path", call(AX_SYS_open, UBASE + 3800, 2, 0644) == 9 && strcmp(recpath, "/bin/sh") == 0 && rec[0] == 2 && rec[1] == 0644);
      check("open_bad_ptr_efault", call(AX_SYS_open, 0x5000, 0, 0) == -AX_EFAULT);
      memset(um + 3900, 0, 4); check("open_empty_path_enoent", call(AX_SYS_open, UBASE + 3900, 0, 0) == -AX_ENOENT);
      { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_execve; g.arg[0] = UBASE + 3800; g.arg[1] = 0xAAA0; g.arg[2] = 0xBBB0;
        check("execve_copies_path_and_forwards_argv_envp_frame", ax_syscall_dispatch(&g) == 0 && strcmp(recpath, "/bin/sh") == 0 && rec[0] == 0xAAA0 && rec[1] == 0xBBB0 && recframe == &g);
        g.arg[0] = 0x5000; check("execve_bad_path_efault", ax_syscall_dispatch(&g) == -AX_EFAULT);
        g.nr = AX_SYS_fork; check("fork_forwards_frame", ax_syscall_dispatch(&g) == 55 && recframe == &g);
        g.nr = AX_SYS_clone; recframe = NULL; check("clone_forwards_frame", ax_syscall_dispatch(&g) == 55 && recframe == &g);
        /* The dispatcher does NOT validate clone flags: everything reaches the backend (musl's thread flag word incl. SYSVSEM/DETACHED, and
         * an unknown bit); accepting or refusing flags is the backend's job (W11 proc.c rejects what it does not support with -EINVAL). */
        g.arg[0] = 0x7d0f00; recframe = NULL; check("clone_musl_thread_mask_forwarded_unchanged", ax_syscall_dispatch(&g) == 55 && recframe == &g && recframe->arg[0] == 0x7d0f00);
        g.arg[0] = 0x7d0f00 | (1ULL << 40); recframe = NULL; check("clone_unknown_bit_also_forwarded_dispatcher_does_not_validate", ax_syscall_dispatch(&g) == 55 && recframe->arg[0] == (0x7d0f00 | (1ULL << 40))); }
      ax_syscall_init(&ops); }
    { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_reboot;
      g.arg[0] = 0xfee1dead; g.arg[1] = 672274793u; g.arg[2] = 0x4321FEDCu; g.arg[3] = 5;
      check("reboot_poweroff_ok_status_forwarded", ax_syscall_dispatch(&g) == 0 && sd_how == AX_SHUTDOWN_POWEROFF && sd_status == 5 && sd_calls == 1);
      g.arg[2] = 0xCDEF0123u; check("reboot_halt", ax_syscall_dispatch(&g) == 0 && sd_how == AX_SHUTDOWN_HALT);
      g.arg[2] = 0x01234567u; g.arg[1] = AX_REBOOT_MAGIC2C; check("reboot_restart_alt_magic2", ax_syscall_dispatch(&g) == 0 && sd_how == AX_SHUTDOWN_RESTART);
      int c = sd_calls;
      g.arg[1] = AX_REBOOT_MAGIC2A; g.arg[2] = AX_REBOOT_CMD_POWER_OFF; check("reboot_magic2a_85072278_accepted", ax_syscall_dispatch(&g) == 0 && sd_calls == c + 1); c = sd_calls;
      g.arg[1] = 852072454u; check("reboot_old_wrong_magic_852072454_rejected", ax_syscall_dispatch(&g) == -AX_EINVAL && sd_calls == c);
      g.arg[1] = AX_REBOOT_MAGIC2B; g.arg[2] = AX_REBOOT_CMD_HALT; check("reboot_magic2b_accepted", ax_syscall_dispatch(&g) == 0); c = sd_calls;
      g.arg[1] = 672274793u;
      g.arg[0] = 0xfee1deae; check("reboot_bad_magic1_einval", ax_syscall_dispatch(&g) == -AX_EINVAL && sd_calls == c);
      g.arg[0] = 0xfee1dead; g.arg[1] = 12345; check("reboot_bad_magic2_einval", ax_syscall_dispatch(&g) == -AX_EINVAL && sd_calls == c);
      g.arg[1] = 672274793u; g.arg[2] = 0x89ABCDEFu; check("reboot_cad_on_unsupported_einval", ax_syscall_dispatch(&g) == -AX_EINVAL && sd_calls == c);
      g.arg[2] = 0xA1B2C3D4u; check("reboot_restart2_unsupported_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
      g.arg[2] = 0x1234; check("reboot_unknown_cmd_einval", ax_syscall_dispatch(&g) == -AX_EINVAL && sd_calls == c);
      g.arg[0] = 0xfee1dead | (1ULL << 32); g.arg[2] = 0x4321FEDCu; check("reboot_magic_low32_compared_like_int", ax_syscall_dispatch(&g) == 0);
      check("test_debug_exit_value", ax_test_debug_exit_value(0) == 0x10 && ax_test_debug_exit_value(1) == 0x11 && ax_test_debug_exit_value(-1) == 0x11);
      ax_syscall_ops_t nosd = ops; nosd.shutdown = NULL; ax_syscall_init(&nosd); g.arg[0] = 0xfee1dead;
      check("reboot_no_backend_enosys", ax_syscall_dispatch(&g) == -AX_ENOSYS);
      g.arg[2] = 0x1234; check("reboot_bad_cmd_einval_even_without_backend", ax_syscall_dispatch(&g) == -AX_EINVAL);
      ax_syscall_init(&ops); }
    { ax_syscall_ops_t o3 = ops; o3.fd_read = b_fdread; o3.fd_write = b_fdwrite; o3.lseek = b_lseek; o3.getdents64 = b_getdents; o3.mkdir = b_mkdir;
      ax_syscall_init(&o3); conlen = 0; memset(um, 'w', 64);
      check("write_real_fd_goes_to_fd_write", call(AX_SYS_write, 6, UBASE, 20) == 20 && fdw_last_fd == 6 && conlen == 0);
      check("write_console_fd_still_console_while_unbound", call(AX_SYS_write, 1, UBASE, 4) == 4 && conlen == 4 && fdw_last_fd == 6);
      check("write_huge_fd_ebadf", call(AX_SYS_write, 0x100000001ULL, UBASE, 4) == -AX_EBADF);
      check("write_lying_backend_count_clamped", call(AX_SYS_write, 77, UBASE, 8) == 8);
      check("write_big_real_fd_chunked", call(AX_SYS_write, 6, UBASE, 6000) == 6000 && fdw_len >= 6000);
      check("read_real_fd", call(AX_SYS_read, 6, UBASE + 100, 25) == 10 && um[100] == 'r' && um[109] == 'r' && um[110] != 'r');
      check("read_real_fd_ebadf_passthrough", call(AX_SYS_read, 8, UBASE + 100, 25) == -AX_EBADF);
      check("read_console_fd0_still_console_while_unbound", call(AX_SYS_read, 0, UBASE, 3) == 3);
      check("lseek_passthrough", call(AX_SYS_lseek, 6, 7, 1) == 71);
      check("lseek_bad_whence_einval", call(AX_SYS_lseek, 6, 0, 9) == -AX_EINVAL);
      check("lseek_huge_fd_ebadf", call(AX_SYS_lseek, 1ULL << 40, 0, 0) == -AX_EBADF);
      memset(um + 2000, 0, 64);
      check("getdents64_ok", call(AX_SYS_getdents64, 6, UBASE + 2000, 100) == 24 && um[2000] == 'd' && um[2023] == 'd' && um[2024] == 0);
      check("getdents64_small_buffer_backend_einval", call(AX_SYS_getdents64, 6, UBASE + 2000, 10) == -AX_EINVAL);
      check("getdents64_range_efault", call(AX_SYS_getdents64, 6, AX_USER_TOP - 8, 100) == -AX_EFAULT);
      check("getdents64_unmapped_copy_efault", call(AX_SYS_getdents64, 6, 0x5000, 100) == -AX_EFAULT);
      check("getdents64_ebadf", call(AX_SYS_getdents64, 9, UBASE + 2000, 100) == -AX_EBADF);
      memcpy(um + 2200, "/srv/newdir", 12);
      check("mkdir_copies_path_and_mode", call(AX_SYS_mkdir, UBASE + 2200, 0755, 0) == 0 && strcmp(mkpath, "/srv/newdir") == 0 && mkmode == 0755);
      check("mkdir_bad_ptr_efault", call(AX_SYS_mkdir, 0x5000, 0755, 0) == -AX_EFAULT);
      ax_syscall_ops_t o4 = o3; o4.getdents64 = b_getdents_lie; ax_syscall_init(&o4);
      check("getdents64_lying_backend_refused", call(AX_SYS_getdents64, 6, UBASE + 2000, 100) == -AX_EINVAL);
      /* fd table bound: console fds also go through fd_read/fd_write */
      ax_syscall_ops_t o5 = o3; o5.fds_bound = 1; ax_syscall_init(&o5); conlen = 0; fdw_last_fd = -1;
      check("bound_write_fd1_uses_fd_write_not_console", call(AX_SYS_write, 1, UBASE, 4) == 4 && fdw_last_fd == 1 && conlen == 0);
      check("bound_read_fd0_uses_fd_read", call(AX_SYS_read, 0, UBASE + 100, 3) == -AX_EBADF);
      { uint64_t iv[2] = { UBASE, 5 }; memcpy(um + 2400, iv, 16);
        check("bound_writev_fd2_uses_fd_write", call(AX_SYS_writev, 2, UBASE + 2400, 1) == 5 && fdw_last_fd == 2 && conlen == 0); }
      ax_syscall_ops_t o6 = o5; o6.fd_write = NULL; o6.fd_read = NULL; ax_syscall_init(&o6);
      check("bound_without_fd_ops_enosys", call(AX_SYS_write, 1, UBASE, 4) == -AX_ENOSYS && call(AX_SYS_read, 0, UBASE, 4) == -AX_ENOSYS);
      ax_syscall_ops_t o7 = ops; o7.fd_write = NULL; o7.fd_read = NULL; ax_syscall_init(&o7);
      check("unbound_unknown_fd_without_fd_ops_ebadf", call(AX_SYS_write, 6, UBASE, 4) == -AX_EBADF && call(AX_SYS_read, 6, UBASE, 4) == -AX_EBADF);
      check("lseek_without_backend_enosys", call(AX_SYS_lseek, 6, 0, 0) == -AX_ENOSYS && call(AX_SYS_getdents64, 6, UBASE, 8) == -AX_ENOSYS && call(AX_SYS_mkdir, UBASE, 0, 0) == -AX_ENOSYS);
      ax_syscall_init(&ops); }
    /* ---- rev 8: sh -c set ---- */
    {
      ax_syscall_ops_t o8 = ops; o8.fcntl = b_fcntl; o8.getid = b_getid; o8.umask = b_umask; o8.setuid = b_setuid; o8.setgid = b_setuid;
      o8.fstatat = b_fstatat; o8.getcwd = b_getcwd; o8.chdir = b_chdir; o8.fork = b_vfork_fork; ax_syscall_init(&o8);
      check("fcntl_dupfd_passes_min_fd", call(AX_SYS_fcntl, 0, AX_F_DUPFD, 10) == 42 && fc_fd == 0 && fc_cmd == AX_F_DUPFD && fc_arg == 10);
      check("fcntl_dupfd_cloexec", call(AX_SYS_fcntl, 3, AX_F_DUPFD_CLOEXEC, 10) == 42 && fc_cmd == AX_F_DUPFD_CLOEXEC);
      check("fcntl_getfd_setfd_getfl_setfl", call(AX_SYS_fcntl, 3, AX_F_GETFD, 0) == 42 && call(AX_SYS_fcntl, 3, AX_F_SETFD, 1) == 42 && call(AX_SYS_fcntl, 3, AX_F_GETFL, 0) == 42 && call(AX_SYS_fcntl, 3, AX_F_SETFL, 04000) == 42 && fc_arg == 04000);
      fc_cmd = 99; check("fcntl_unknown_cmd_einval_no_backend_call", call(AX_SYS_fcntl, 3, 5 /*F_GETLK*/, 0) == -AX_EINVAL && fc_cmd == 99);
      check("fcntl_dupfd_min_too_big_einval", call(AX_SYS_fcntl, 3, AX_F_DUPFD, 1ULL << 31) == -AX_EINVAL);
      check("fcntl_huge_fd_ebadf", call(AX_SYS_fcntl, 1ULL << 40, AX_F_GETFD, 0) == -AX_EBADF);
      check("getuid_family_maps_which", call(AX_SYS_getuid,0,0,0) == 1000 && call(AX_SYS_geteuid,0,0,0) == 1001 && call(AX_SYS_getgid,0,0,0) == 1002 && call(AX_SYS_getegid,0,0,0) == 1003);
      check("umask_masks_to_0777", call(AX_SYS_umask, 0xFFFFF000ULL | 022, 0, 0) == 022 && um_mask == 022);
      check("setuid_minus1_einval", call(AX_SYS_setuid, 0xFFFFFFFFULL, 0, 0) == -AX_EINVAL && call(AX_SYS_setuid, 1000, 0, 0) == 0 && su_id == 1000);
      check("setuid_uses_low_32_bits", call(AX_SYS_setuid, 0x100000000ULL + 7, 0, 0) == 0 && su_id == 7);
      /* stat family */
      memcpy(um + 2500, "/etc/passwd", 12); memset(um + 2600, 0, 160);
      check("stat_copies_144_bytes", call(AX_SYS_stat, UBASE + 2500, UBASE + 2600, 0) == 0 && um[2600] == 's' && um[2600 + 143] == 's' && um[2600 + 144] == 0 && sa_dirfd == AX_AT_FDCWD && sa_flags == 0 && strcmp(sa_path, "/etc/passwd") == 0);
      check("lstat_sets_nofollow", call(AX_SYS_lstat, UBASE + 2500, UBASE + 2600, 0) == 0 && sa_flags == AX_AT_SYMLINK_NOFOLLOW);
      check("newfstatat_dirfd_flags", call4(AX_SYS_newfstatat, (uint64_t)(int64_t)-100 & 0xFFFFFFFFu, UBASE + 2500, UBASE + 2600, 0x100) == 0 && sa_dirfd == -100 && sa_flags == 0x100);
      check("newfstatat_bad_flags_einval", call4(AX_SYS_newfstatat, 3, UBASE + 2500, UBASE + 2600, 0x4) == -AX_EINVAL);
      sa_calls = 0; check("stat_bad_buf_efault_before_backend", call(AX_SYS_stat, UBASE + 2500, AX_USER_TOP - 8, 0) == -AX_EFAULT && sa_calls == 0);
      check("stat_unmapped_buf_efault", call(AX_SYS_stat, UBASE + 2500, 0x5000, 0) == -AX_EFAULT);
      check("stat_bad_path_efault", call(AX_SYS_stat, 0x5000, UBASE + 2600, 0) == -AX_EFAULT);
      um[2700] = 0; sa_calls = 0;
      check("stat_empty_path_enoent", call(AX_SYS_stat, UBASE + 2700, UBASE + 2600, 0) == -AX_ENOENT && sa_calls == 0);
      check("newfstatat_empty_path_with_flag_reaches_backend", call4(AX_SYS_newfstatat, 5, UBASE + 2700, UBASE + 2600, AX_AT_EMPTY_PATH) == 0 && sa_calls == 1 && sa_path[0] == 0 && sa_dirfd == 5);
      /* getcwd */
      memset(um + 2800, 0, 32);
      check("getcwd_returns_len_incl_nul_and_copies", call(AX_SYS_getcwd, UBASE + 2800, 64, 0) == 5 && strcmp((char *)um + 2800, "/usr") == 0 && um[2805] == 0);
      check("getcwd_small_buffer_erange", call(AX_SYS_getcwd, UBASE + 2800, 4, 0) == -AX_ERANGE && call(AX_SYS_getcwd, UBASE + 2800, 0, 0) == -AX_ERANGE);
      check("getcwd_bad_user_range_efault", call(AX_SYS_getcwd, AX_USER_TOP - 2, 64, 0) == -AX_EFAULT && call(AX_SYS_getcwd, 0x5000, 64, 0) == -AX_EFAULT);
      { ax_syscall_ops_t o = o8; o.getcwd = b_getcwd_lie; ax_syscall_init(&o);
        check("getcwd_lying_backend_refused", call(AX_SYS_getcwd, UBASE + 2800, 64, 0) == -AX_EINVAL);
        o.getcwd = b_getcwd_zero; ax_syscall_init(&o);
        check("getcwd_zero_length_refused", call(AX_SYS_getcwd, UBASE + 2800, 64, 0) == -AX_EINVAL); ax_syscall_init(&o8); }
      memcpy(um + 2900, "/home", 6);
      check("chdir_copies_path", call(AX_SYS_chdir, UBASE + 2900, 0, 0) == 0 && strcmp(cd_path, "/home") == 0);
      memcpy(um + 2950, "/nodir", 7);
      check("chdir_backend_error_passthrough", call(AX_SYS_chdir, UBASE + 2950, 0, 0) == -AX_ENOENT);
      um[2700] = 0;
      check("chdir_bad_ptr_efault_and_empty_enoent", call(AX_SYS_chdir, 0x5000, 0, 0) == -AX_EFAULT && call(AX_SYS_chdir, UBASE + 2700, 0, 0) == -AX_ENOENT);
      /* vfork == fork (decision recorded in SYSCALL-KERNEL.md): the SAME fork op, same frame, child is a copy */
      vf_calls = 0; vf_frame = NULL;
      { ax_syscall_frame_t f; memset(&f, 0, sizeof f); f.nr = AX_SYS_vfork;
        check("vfork_calls_fork_op_with_frame", ax_syscall_dispatch(&f) == 77 && vf_calls == 1 && vf_frame == &f); }
      check("rt_sigreturn_intentionally_enosys", call(AX_SYS_rt_sigreturn, 0, 0, 0) == -AX_ENOSYS);
      /* every new op absent -> ENOSYS */
      ax_syscall_init(&ops);
      check("rev8_without_backends_enosys", call(AX_SYS_fcntl, 0, AX_F_GETFD, 0) == -AX_ENOSYS && call(AX_SYS_geteuid,0,0,0) == -AX_ENOSYS && call(AX_SYS_umask,0,0,0) == -AX_ENOSYS
          && call(AX_SYS_stat, UBASE + 2500, UBASE + 2600, 0) == -AX_ENOSYS && call(AX_SYS_getcwd, UBASE, 8, 0) == -AX_ENOSYS && call(AX_SYS_chdir, UBASE + 2900, 0, 0) == -AX_ENOSYS
          && call(AX_SYS_vfork, 0, 0, 0) == -AX_ENOSYS);
    }
    /* ---- L10-W12 findings (1)-(3): behaviour probes against the Linux oracle ---- */
    {
      uint64_t iv[2];
      iv[0] = UBASE; iv[1] = 1ULL << 63; memcpy(um + 4000, iv, 16);
      check("writev_single_len_2p63_einval", call(AX_SYS_writev, 1, UBASE + 4000, 1) == -AX_EINVAL);
      iv[1] = UINT64_MAX; memcpy(um + 4000, iv, 16);
      check("writev_single_len_u64max_einval", call(AX_SYS_writev, 1, UBASE + 4000, 1) == -AX_EINVAL);
      iv[1] = (uint64_t)INT64_MAX; memcpy(um + 4000, iv, 16);
      check("writev_single_len_int64max_efault", call(AX_SYS_writev, 1, UBASE + 4000, 1) == -AX_EFAULT);
      { uint64_t two[4] = { UBASE, (uint64_t)INT64_MAX, UBASE, 1 }; memcpy(um + 4016, two, 32);
        check("writev_sum_overflow_first_iov_efault_not_einval", call(AX_SYS_writev, 1, UBASE + 4016, 2) == -AX_EFAULT); }
      iv[0] = 1; iv[1] = 4; memcpy(um + 4000, iv, 16);
      check("writev_base_0x1_efault_via_fixup", call(AX_SYS_writev, 1, UBASE + 4000, 1) == -AX_EFAULT);
      check("write_ptr_0x1_efault_via_fixup", call(AX_SYS_write, 1, 1, 4) == -AX_EFAULT);
      check("ioctl_fd_minus1_ebadf", call(AX_SYS_ioctl, (uint64_t)-1, AX_TCGETS, UBASE) == -AX_EBADF);
      check("ioctl_fd_int_max_plus1_ebadf", call(AX_SYS_ioctl, 1ULL << 31, AX_TCGETS, UBASE) == -AX_EBADF);
      check("ioctl_fd_minus1_ebadf_even_with_ioctl_op", call(AX_SYS_ioctl, (uint64_t)-1, 0x5401, UBASE) == -AX_EBADF);
    }
    /* ---- ioctl staging (dispatcher owns the kernel buffer; see ax_syscall_ops_t.ioctl) ---- */
    {
      ax_syscall_ops_t oi = ops; oi.ioctl = b_ioctl; ax_syscall_init(&oi);
      #define IOC(cmd, arg) call(AX_SYS_ioctl, 5, (cmd), (arg))
      io_calls = 0; io_ret = 0;
      /* OUT: zero-filled staging, copied out only the exact size */
      memset(um + 100, 'x', 64);
      check("ioctl_out_tcgets_36_bytes_and_no_more", IOC(AX_TCGETS, UBASE + 100) == 0 && um[100] == 'T' && um[135] == 'T' && um[136] == 'x' && io_fd == 5 && io_kbuf != NULL && io_kbuf != (void *)(uintptr_t)(UBASE + 100));
      check("ioctl_out_winsz_8_bytes", (memset(um + 100, 'x', 16), IOC(AX_TIOCGWINSZ, UBASE + 100)) == 0 && um[107] == 'T' && um[108] == 'x');
      check("ioctl_out_pgrp_sid_4_bytes", (memset(um + 100, 'x', 16), IOC(AX_TIOCGPGRP, UBASE + 100)) == 0 && um[103] == 'T' && um[104] == 'x' && IOC(AX_TIOCGSID, UBASE + 100) == 0);
      check("ioctl_positive_result_passed_and_copied_out", (memset(um + 100, 'x', 16), IOC(AX_FIONREAD, UBASE + 100)) == 7 && um[100] == 'T');
      /* IN: user data reaches the backend in the staging buffer */
      for (int i = 0; i < 36; i++) um[200 + i] = (uint8_t)(i + 1);
      check("ioctl_in_tcsets_36_bytes_copied_in", IOC(AX_TCSETS, UBASE + 200) == 0 && io_in[0] == 1 && io_in[35] == 36);
      um[300] = 9; um[301] = 0; um[302] = 0; um[303] = 0; um[304] = 0x77;
      check("ioctl_in_pgrp_4_bytes_only", IOC(AX_TIOCSPGRP, UBASE + 300) == 0 && io_in[0] == 9 && io_in[4] != 0x77);
      check("ioctl_in_winsz_fionbio", IOC(AX_TIOCSWINSZ, UBASE + 200) == 0 && IOC(AX_FIONBIO, UBASE + 300) == 0);
      /* OUT never leaks old stack contents: after a call that filled 44 bytes, an op that writes nothing returns zeros */
      memset(um + 100, 'x', 64);
      (void)IOC(0x802c542aU, UBASE + 100);
      check("ioctl_out_staging_is_zeroed_when_backend_writes_nothing", (memset(um + 100, 'x', 16), IOC(AX_TIOCOUTQ, UBASE + 100)) == 0 && um[100] == 0 && um[103] == 0 && um[104] == 'x');
      /* TIOCSTI (IN 1 byte: pointer to a char) and TIOCPKT (IN 4 bytes: pointer to int, pty master) -- L07-W10 correction */
      memset(io_in, 0, sizeof io_in); um[500] = 'q'; um[501] = 0x77;
      check("ioctl_in_tiocsti_1_byte_only", IOC(AX_TIOCSTI, UBASE + 500) == 0 && io_in[0] == 'q' && io_in[1] == 0 && io_calls > 0);
      memset(io_in, 0, sizeof io_in); um[510] = 1; um[511] = um[512] = um[513] = 0; um[514] = 0x77;
      check("ioctl_in_tiocpkt_4_bytes_only", IOC(AX_TIOCPKT, UBASE + 510) == 0 && io_in[0] == 1 && io_in[4] == 0);
      io_calls = 0;
      check("ioctl_tiocsti_tiocpkt_null_efault_no_op", IOC(AX_TIOCSTI, 0) == -AX_EFAULT && IOC(AX_TIOCPKT, 0) == -AX_EFAULT && io_calls == 0);
      /* no-arg: kbuf NULL, user pointer ignored (even garbage) */
      check("ioctl_noarg_kbuf_null_pointer_ignored", IOC(AX_TIOCNOTTY, 0x5000) == 0 && io_kbuf == NULL && IOC(AX_FIOCLEX, 0xdeadbeef) == 0 && io_kbuf == NULL && IOC(AX_FIONCLEX, 0) == 0 && IOC(AX_TIOCEXCL, 1) == 0);
      /* by value: the integer arrives as the 'pointer', no EFAULT even for values that are no valid address */
      check("ioctl_byval_tiocsctty_value_not_staged", IOC(AX_TIOCSCTTY, 1) == 0 && io_kb_val == 1 && io_cmd == AX_TIOCSCTTY && IOC(AX_TIOCSCTTY, 0) == 0 && io_kb_val == 0);
      check("ioctl_byval_tcsbrk_tcxonc_tcflsh_tiocsig", IOC(AX_TCFLSH, 2) == 0 && io_kb_val == 2 && IOC(AX_TCXONC, 1) == 0 && io_kb_val == 1 && IOC(AX_TCSBRK, 0) == 0 && IOC(AX_TIOCSIG, 15) == 0 && io_kb_val == 15);
      check("ioctl_byval_huge_value_is_passed_unchanged", IOC(AX_TCFLSH, 0xdeadbeefcafeULL) == 0 && io_kb_val == 0xdeadbeefcafeULL);
      /* generic _IOC decode */
      memset(um + 100, 'x', 64);
      check("ioctl_generic_fs_ioc_getflags_out_8", IOC(0x80086601U, UBASE + 100) == 0 && um[107] == 'T' && um[108] == 'x');
      um[400] = 5; um[401] = um[402] = um[403] = 0;
      check("ioctl_generic_fat_set_attributes_in_4", IOC(0x40047211U, UBASE + 400) == 0 && io_in[0] == 5);
      memset(um + 100, 'x', 64);
      check("ioctl_generic_tcgets2_out_44", IOC(0x802c542aU, UBASE + 100) == 0 && um[143] == 'T' && um[144] == 'x');
      io_calls = 0;
      check("ioctl_generic_size_4096_full_buffer_reaches_op", IOC((2U << 30) | (4096U << 16) | 0x7700, UBASE + 256) == 0 && io_calls == 1 && um[256 + 4095] == 'Z');
      check("ioctl_generic_size_4097_einval_op_not_called", IOC((2U << 30) | (4097U << 16) | 0x7700, UBASE + 256) == -AX_EINVAL && io_calls == 1
            && IOC((3U << 30) | (0x3fffU << 16) | 0x7700, UBASE + 256) == -AX_EINVAL && io_calls == 1);
      check("ioctl_unknown_legacy_enotty_no_op_call", IOC(0x5499, UBASE) == -AX_ENOTTY && io_calls == 1);
      /* errors before the op runs */
      io_calls = 0;
      check("ioctl_null_buffer_efault_no_op", IOC(AX_TCGETS, 0) == -AX_EFAULT && IOC(AX_TCSETS, 0) == -AX_EFAULT && io_calls == 0);
      check("ioctl_bad_range_efault_no_op", IOC(AX_TCGETS, AX_USER_TOP - 8) == -AX_EFAULT && io_calls == 0);
      check("ioctl_copy_in_fault_efault_no_op", IOC(AX_TCSETS, 0x5000) == -AX_EFAULT && io_calls == 0);
      /* copy-out fault: the op ran */
      check("ioctl_copy_out_fault_efault_op_ran", IOC(AX_TCGETS, 0x400000) == -AX_EFAULT && io_calls == 1);
      { int c0 = cp_calls, f0 = cp_faults; io_calls = 0;   /* usercheck follow-up: which path produced the EFAULT */
        check("range_efault_before_arch_copy_ioctl_in_ptr8", IOC(AX_TCSETS, 8) == -AX_EFAULT && io_calls == 0 && cp_calls == c0);
        check("copy_fault_efault_via_arch_copy_ioctl_in_ptr0x400000_no_op", IOC(AX_TCSETS, 0x400000) == -AX_EFAULT && io_calls == 0 && cp_faults == f0 + 1);
        io_calls = 0; c0 = cp_calls; f0 = cp_faults;
        check("range_efault_before_arch_copy_ioctl_out_ptr0x5000_op_not_run", IOC(AX_TCGETS, 0x5000) == -AX_EFAULT && io_calls == 0 && cp_calls == c0);
        io_calls = 0; f0 = cp_faults;
        check("copy_fault_efault_via_arch_copy_ioctl_out_ptr0x400000_op_ran", IOC(AX_TCGETS, 0x400000) == -AX_EFAULT && io_calls == 1 && cp_faults == f0 + 1); }
      /* op error: no copy-out, error passed; absurd result clamped */
      memset(um + 100, 'x', 64); io_ret = -AX_EPERM;
      check("ioctl_op_error_passthrough_no_copy_out", IOC(AX_TCGETS, UBASE + 100) == -AX_EPERM && um[100] == 'x');
      io_ret = -5000;
      check("ioctl_result_below_minus_4095_clamped", IOC(AX_TCGETS, UBASE + 100) == -AX_EINVAL);
      io_ret = 0;
      /* console fast path only while fds are unbound; unknown cmd on a console fd is ENOTTY */
      io_calls = 0;
      check("ioctl_console_fast_path_while_unbound", call(AX_SYS_ioctl, 1, AX_TCGETS, UBASE) == 0 && io_calls == 0);
      { ax_syscall_ops_t ob = oi; ob.fds_bound = 1; ax_syscall_init(&ob); io_calls = 0;
        check("ioctl_console_fd_goes_to_op_once_bound", call(AX_SYS_ioctl, 1, AX_TCGETS, UBASE + 100) == 0 && io_calls == 1);
        ob.ioctl = NULL; ax_syscall_init(&ob);
        check("ioctl_bound_without_op_enosys", call(AX_SYS_ioctl, 1, AX_TCGETS, UBASE) == -AX_ENOSYS); }
      { ax_syscall_ops_t oc = ops; ax_syscall_init(&oc);
        check("ioctl_unknown_cmd_on_console_fd_enotty", call(AX_SYS_ioctl, 1, 0x5499, UBASE) == -AX_ENOTTY); }
      #undef IOC
      ax_syscall_init(&ops);
    }
    /* getrandom flag matrix, oracle = host Linux 7.2.15 (probe program run on the dev machine) */
    {
      memset(um + 100, 0, 16);
      check("getrandom_flags_0_ok", call(AX_SYS_getrandom, UBASE + 100, 8, 0) == 8);
      check("getrandom_nonblock_ok", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_NONBLOCK) == 8);
      check("getrandom_random_ok", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_RANDOM) == 8);
      check("getrandom_insecure_ok", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_INSECURE) == 8);
      check("getrandom_random_nonblock_ok", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_RANDOM | AX_GRND_NONBLOCK) == 8);
      check("getrandom_insecure_nonblock_ok", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_INSECURE | AX_GRND_NONBLOCK) == 8);
      check("getrandom_random_and_insecure_einval", call(AX_SYS_getrandom, UBASE + 100, 8, AX_GRND_RANDOM | AX_GRND_INSECURE) == -AX_EINVAL);
      check("getrandom_all_three_flags_einval", call(AX_SYS_getrandom, UBASE + 100, 8, 7) == -AX_EINVAL);
      check("getrandom_unknown_bit_einval", call(AX_SYS_getrandom, UBASE + 100, 8, 8) == -AX_EINVAL && call(AX_SYS_getrandom, UBASE + 100, 8, 0x80000000ULL) == -AX_EINVAL);
      check("getrandom_flags_upper_32_bits_ignored", call(AX_SYS_getrandom, UBASE + 100, 8, 1ULL << 32) == 8 && call(AX_SYS_getrandom, UBASE + 100, 8, (1ULL << 32) | 6) == -AX_EINVAL);
      check("getrandom_count_0_returns_0", call(AX_SYS_getrandom, UBASE + 100, 0, 0) == 0);
      check("getrandom_count_0_ptr_0x1_ok", call(AX_SYS_getrandom, 1, 0, 0) == 0);
      check("getrandom_bad_ptr_efault", call(AX_SYS_getrandom, 0x5000, 8, 0) == -AX_EFAULT && call(AX_SYS_getrandom, AX_USER_TOP, 8, 0) == -AX_EFAULT);
      check("getrandom_count_0_kernel_ptr_efault_user_top_ok", call(AX_SYS_getrandom, 0xffff800000000000ULL, 0, 0) == -AX_EFAULT && call(AX_SYS_getrandom, AX_USER_TOP, 0, 0) == 0);
      check("getrandom_flags_checked_before_pointer", call(AX_SYS_getrandom, 0x5000, 8, 6) == -AX_EINVAL && call(AX_SYS_getrandom, 0x5000, 8, 8) == -AX_EINVAL);
      check("getrandom_huge_count_bad_ptr_efault", call(AX_SYS_getrandom, 1, 1ULL << 40, 0) == -AX_EFAULT);
    }
    /* ---- getrandom backend wiring: handler vs the L16 ax_rng_getrandom contract (fake backend) ---- */
    {
      _Static_assert(AX_RNG_NONBLOCK == AX_GRND_NONBLOCK && AX_RNG_RANDOM == AX_GRND_RANDOM && AX_RNG_INSECURE == AX_GRND_INSECURE, "flag values must match L16's");
      #define GR(p, n, fl) call(AX_SYS_getrandom, (p), (n), (fl))
      rng_seeded = 1; rng_calls = 0; rng_maxn = 0; rng_fail_after = -1;
      memset(um + 1000, 0, 600);
      check("getrandom_seeded_600_in_3_chunks_256_256_88", GR(UBASE + 1000, 600, 0) == 600 && rng_calls == 3 && rng_sizes[0] == 256 && rng_sizes[1] == 256 && rng_sizes[2] == 88 && um[1000] == 0x5A && um[1599] == 0x5A);
      check("getrandom_backend_never_sees_more_than_256", rng_maxn == 256);
      rng_calls = 0;
      check("getrandom_256_is_one_call_257_is_two", GR(UBASE + 1000, 256, 0) == 256 && rng_calls == 1 && GR(UBASE + 1000, 257, 0) == 257 && rng_calls == 3 && rng_sizes[2] == 1);
      rng_calls = 0;
      check("getrandom_count_0_no_backend_call", GR(UBASE + 1000, 0, 0) == 0 && rng_calls == 0);
      check("getrandom_validated_flags_passed_through_unchanged", GR(UBASE + 1000, 8, AX_GRND_NONBLOCK | AX_GRND_INSECURE) == 8 && rng_last_flags == 5 && GR(UBASE + 1000, 8, AX_GRND_RANDOM) == 8 && rng_last_flags == 2 && GR(UBASE + 1000, 8, (1ULL << 32) | 1) == 8 && rng_last_flags == 1);
      rng_calls = 0;
      check("getrandom_invalid_flags_never_reach_backend", GR(UBASE + 1000, 8, 6) == -AX_EINVAL && GR(UBASE + 1000, 8, 8) == -AX_EINVAL && rng_calls == 0);
      rng_seeded = 0;
      memset(um + 1000, 0, 16);
      check("getrandom_unseeded_insecure_returns_n_best_effort", GR(UBASE + 1000, 8, AX_GRND_INSECURE) == 8 && um[1000] == 0xA5);
      check("getrandom_unseeded_no_insecure_eagain", GR(UBASE + 1000, 8, 0) == -AX_EAGAIN && GR(UBASE + 1000, 8, AX_GRND_RANDOM) == -AX_EAGAIN);
      check("getrandom_unseeded_nonblock_eagain_too", GR(UBASE + 1000, 8, AX_GRND_NONBLOCK) == -AX_EAGAIN);
      check("getrandom_eagain_on_first_chunk_leaves_user_buffer_untouched", (memset(um + 1000, 'x', 8), GR(UBASE + 1000, 600, 0)) == -AX_EAGAIN && um[1000] == 'x');
      rng_seeded = 1;
      /* error after progress: bytes done so far */
      rng_calls = 0; rng_fail_after = 2;
      check("getrandom_error_after_progress_returns_bytes_done", GR(UBASE + 1000, 600, 0) == 512);
      rng_fail_after = -1;
      /* copy-out fault mid-way: 300 bytes mapped at the end of um, ask for 600: first chunk ok, second chunk faults */
      check("getrandom_copy_out_fault_midway_returns_bytes_copied", GR(UBASE + sizeof um - 300, 600, 0) == 256);
      check("getrandom_copy_out_fault_first_chunk_efault", GR(UBASE + sizeof um + 100, 8, 0) == -AX_EFAULT && GR(UBASE + sizeof um, 8, 0) == -AX_EFAULT);
      /* a backend that returns the wrong count is a bug: EINVAL, not a lie */
      { ax_syscall_ops_t os = ops; os.random_fill = b_rand_short; ax_syscall_init(&os);
        check("getrandom_short_backend_count_einval", GR(UBASE + 1000, 8, 0) == -AX_EINVAL); ax_syscall_init(&ops); }
      #undef GR
    }
    /* ---- the REAL ax_rng_getrandom (kernel/core/random.c, L16 T020, host-compiled and linked) behind the dispatcher ---- */
    {
      long (*typecheck)(void *, size_t, unsigned) = ax_rng_getrandom;   /* the op must have exactly this type (see run.sh negative) */
      ax_syscall_ops_t orl = ops; orl.random_fill = ax_rng_getrandom; ax_syscall_init(&orl);
      #define NZ(off, n) ({ int z = 1; for (size_t i_ = 0; i_ < (n); i_++) if (um[(off) + i_]) z = 0; !z; })
      check("real_rng_function_type_matches_op", typecheck == orl.random_fill);
      rng_init();
      check("real_rng_starts_unseeded", rng_seed_state() == RNG_UNSEEDED);
      memset(um + 1000, 0, 16);
      check("real_rng_unseeded_flags0_eagain_buffer_untouched", call(AX_SYS_getrandom, UBASE + 1000, 16, 0) == -AX_EAGAIN && !NZ(1000, 16));
      check("real_rng_unseeded_nonblock_eagain", call(AX_SYS_getrandom, UBASE + 1000, 16, AX_GRND_NONBLOCK) == -AX_EAGAIN);
      check("real_rng_unseeded_random_eagain", call(AX_SYS_getrandom, UBASE + 1000, 16, AX_GRND_RANDOM) == -AX_EAGAIN);
      check("real_rng_unseeded_insecure_returns_16_nonzero", call(AX_SYS_getrandom, UBASE + 1000, 16, AX_GRND_INSECURE) == 16 && NZ(1000, 16));
      check("real_rng_unseeded_insecure_600_in_chunks", call(AX_SYS_getrandom, UBASE + 1000, 600, AX_GRND_INSECURE | AX_GRND_NONBLOCK) == 600 && NZ(1300, 300));
      { uint8_t seed[64]; for (int i = 0; i < 64; i++) seed[i] = (uint8_t)(i * 7 + 1);   /* fixed test seed, not secret */
        rng_add_entropy(seed, sizeof seed, 256); }
      check("real_rng_seeded_after_256_credited_bits", rng_seed_state() == RNG_SEEDED);
      memset(um + 1000, 0, 700);
      check("real_rng_seeded_flags0_returns_16_nonzero", call(AX_SYS_getrandom, UBASE + 1000, 16, 0) == 16 && NZ(1000, 16));
      memcpy(um + 2000, um + 1000, 16);
      check("real_rng_two_calls_differ", call(AX_SYS_getrandom, UBASE + 1000, 16, 0) == 16 && memcmp(um + 2000, um + 1000, 16) != 0);
      memset(um + 1000, 0, 700);
      check("real_rng_seeded_600_all_chunks_filled", call(AX_SYS_getrandom, UBASE + 1000, 600, 0) == 600 && NZ(1000, 16) && NZ(1256, 16) && NZ(1512, 16) && um[1600] == 0);
      check("real_rng_seeded_nonblock_ok", call(AX_SYS_getrandom, UBASE + 1000, 16, AX_GRND_NONBLOCK) == 16);
      check("real_rng_random_and_insecure_still_einval_from_dispatcher", call(AX_SYS_getrandom, UBASE + 1000, 16, 6) == -AX_EINVAL);
      #undef NZ
      (void)typecheck;
      rng_init();   /* leave the RNG unseeded for anything after */
      ax_syscall_init(&ops);
    }
    /* ---- c1: final result guard (restart codes never reach ring 3) ---- */
    {
      /* border rows: an off-by-one in the range fails the named row */
      static const struct { int64_t in, out; const char *n; } B[] = {
        { -4096, -4096, "m4096_below_range_unchanged" }, { -4095, -AX_EINVAL, "m4095_range_start_einval" },
        { -516, -AX_EINTR, "m516_restartblock_eintr" }, { -515, -AX_EINVAL, "m515_enoiocmd_einval" },
        { -514, -AX_EINTR, "m514_restartnohand_eintr" }, { -513, -AX_EINTR, "m513_restartnointr_eintr" },
        { -512, -AX_EINTR, "m512_restartsys_eintr" }, { -511, -511, "m511_gap_unchanged" },
        { -134, -134, "m134_gap_unchanged" }, { -133, -133, "m133_errno_unchanged" }, { 0, 0, "zero_unchanged" }, { 1, 1, "one_unchanged" } };
      for (unsigned i = 0; i < sizeof B / sizeof B[0]; i++) {
        char nm[64]; snprintf(nm, sizeof nm, "guard_border_%s", B[i].n);
        check(nm, ax_syscall_final_guard(AX_SYS_getpid, B[i].in) == B[i].out);
      }
      /* whole range vs the labelled copy of W11's mapping: equal except ioctl -515 and the -511..-134 gap rule (both mapped by neither) */
      int diffs = 0, ioctl_diff = 0;
      for (int64_t r = -4200; r <= 5; r++) {
        if (ax_syscall_final_guard(AX_SYS_read, r) != w11_final_guard(r)) { diffs++; printf("# guard differs from W11 copy at %lld\n", (long long)r); }
        int64_t g = ax_syscall_final_guard(AX_SYS_ioctl, r);
        if (g != w11_final_guard(r)) { if (r == -515 && g == -AX_ENOTTY) ioctl_diff++; else { diffs++; printf("# ioctl guard differs at %lld\n", (long long)r); } }
      }
      check("guard_equals_w11_copy_everywhere_except_ioctl_515", diffs == 0 && ioctl_diff == 1);
      check("guard_ioctl_515_is_enotty_others_einval", ax_syscall_final_guard(AX_SYS_ioctl, -515) == -AX_ENOTTY && ax_syscall_final_guard(AX_SYS_read, -515) == -AX_EINVAL && ax_syscall_final_guard(AX_SYS_wait4, -515) == -AX_EINVAL);
      /* through real handlers: the guard sits on the dispatcher return path, so every handler is covered */
      ax_syscall_ops_t og = ops; og.wait4 = gf_wait4; og.ioctl = gf_ioctl; og.fd_read = gf_fdread; og.fds_bound = 1; og.random_fill = gf_rng;
      ax_syscall_init(&og);
      static const int64_t codes[] = { -512, -513, -514, -515, -516, -600, -1000 };
      static const int64_t want[]  = { -AX_EINTR, -AX_EINTR, -AX_EINTR, -AX_EINVAL, -AX_EINTR, -AX_EINVAL, -AX_EINVAL };
      int ok_w = 1, ok_i = 1, ok_r = 1, ok_g = 1;
      for (unsigned i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        g_ret = codes[i];
        if (call(AX_SYS_wait4, (uint64_t)-1, UBASE + 3000, 0) != want[i]) { ok_w = 0; printf("# wait4 %lld -> wrong\n", (long long)codes[i]); }
        if (call(AX_SYS_read, 5, UBASE + 3100, 8) != want[i]) { ok_r = 0; printf("# read %lld -> wrong\n", (long long)codes[i]); }
        if (call(AX_SYS_getrandom, UBASE + 3200, 8, 0) != want[i]) { ok_g = 0; printf("# getrandom %lld -> wrong\n", (long long)codes[i]); }
        int64_t wi = codes[i] == -515 ? -AX_ENOTTY : want[i];
        if (call(AX_SYS_ioctl, 1, AX_TCGETS, UBASE + 3300) != wi) { ok_i = 0; printf("# ioctl %lld -> wrong\n", (long long)codes[i]); }
      }
      check("guard_wait4_all_codes", ok_w); check("guard_read_all_codes", ok_r); check("guard_getrandom_all_codes", ok_g);
      check("guard_ioctl_all_codes_515_enotty", ok_i);
      g_ret = -AX_EINTR; check("guard_real_errno_eintr_unchanged", call(AX_SYS_wait4, (uint64_t)-1, UBASE + 3000, 0) == -AX_EINTR);
      g_ret = 7; check("guard_success_value_unchanged", call(AX_SYS_wait4, (uint64_t)-1, UBASE + 3000, 0) == 7);
      ax_syscall_init(&ops);
    }
    /* ---- c2: internal rt_sigaction/rt_sigprocmask diffed against the host Linux 7.2.15 probe table ---- */
    {
      #define SA(sig, act, old) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigaction; g_.arg[0] = (sig); g_.arg[1] = (act); g_.arg[2] = (old); g_.arg[3] = 8; ax_syscall_dispatch(&g_); })
      memset(um + 3000, 0xFF, 64);
      check("sigaction_sig_is_int32_high_bits_ignored", SA((1ULL << 32) | 10, 0, UBASE + 3000) == 0 && um[3000] == 0);
      check("sigaction_sig_2p32_or_0_einval", SA(1ULL << 32, 0, 0) == -AX_EINVAL);
      { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_rt_sigaction; g.arg[0] = 0xFFFFFFFFULL; g.arg[3] = 8;
        check("sigaction_sig_minus1_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[0] = 64; check("sigaction_sig_64_ok", ax_syscall_dispatch(&g) == 0);
        g.arg[0] = 65; check("sigaction_sig_65_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[0] = 10; g.arg[3] = 16; check("sigaction_sigsetsize_16_einval", ax_syscall_dispatch(&g) == -AX_EINVAL); }
      memset(um + 3000, 0xFF, 64); check("sigaction_sigkill_query_only_ok", SA(9, 0, UBASE + 3000) == 0 && um[3000] == 0);
      #undef SA
      { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_rt_sigaction; g.arg[0] = 10; g.arg[1] = 8; g.arg[3] = 8;
        check("sigaction_unmapped_new_action_efault", ax_syscall_dispatch(&g) == -AX_EFAULT);
        g.arg[1] = UBASE + 3100; check("sigaction_mapped_new_action_ok", ax_syscall_dispatch(&g) == 0); }
      { ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_rt_sigprocmask; g.arg[3] = 8;
        g.arg[0] = (1ULL << 32) | 2; g.arg[1] = UBASE + 3100; g.arg[2] = UBASE + 3000;
        check("sigprocmask_how_is_int32_high_bits_ignored", ax_syscall_dispatch(&g) == 0);
        g.arg[0] = (1ULL << 32) | 3; check("sigprocmask_how_3_with_high_bits_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[0] = 0xFFFFFFFFULL; check("sigprocmask_how_minus1_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[0] = 9; g.arg[1] = 0; g.arg[2] = 0; check("sigprocmask_bad_how_without_set_ok", ax_syscall_dispatch(&g) == 0);
        g.arg[0] = 0; g.arg[3] = 4; check("sigprocmask_size_4_null_pointers_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[3] = 16; check("sigprocmask_size_16_einval", ax_syscall_dispatch(&g) == -AX_EINVAL);
        g.arg[3] = 8; g.arg[1] = 8; g.arg[2] = UBASE + 3000; check("sigprocmask_unmapped_set_efault", ax_syscall_dispatch(&g) == -AX_EFAULT);
        g.arg[1] = 0; g.arg[2] = 8; check("sigprocmask_unmapped_oldset_efault", ax_syscall_dispatch(&g) == -AX_EFAULT); }
    }
    /* ---- c3: setpgid / getpgid / getpgrp / setsid / getsid ---- */
    {
      check("pgid_ops_null_slots_enosys", call(AX_SYS_setpgid, 0, 0, 0) == -AX_ENOSYS && call(AX_SYS_getpgid, 0, 0, 0) == -AX_ENOSYS && call(AX_SYS_getpgrp, 0, 0, 0) == -AX_ENOSYS
            && call(AX_SYS_setsid, 0, 0, 0) == -AX_ENOSYS && call(AX_SYS_getsid, 0, 0, 0) == -AX_ENOSYS);
      ax_syscall_ops_t op = ops; op.setpgid = f_setpgid; op.getpgid = f_getpgid; op.getpgrp = f_getpgrp; op.setsid = f_setsid; op.getsid = f_getsid; ax_syscall_init(&op);
      pg_calls = 0; pg_ret = 0;
      check("setpgid_ids_reach_backend_exactly", call(AX_SYS_setpgid, 12, 34, 0) == 0 && pg_a == 12 && pg_b == 34 && pg_calls == 1);
      check("setpgid_zero_zero_means_self_passed_through", call(AX_SYS_setpgid, 0, 0, 0) == 0 && pg_a == 0 && pg_b == 0);
      check("setpgid_high_bits_ignored_sign_extended", call(AX_SYS_setpgid, (1ULL << 32) | 7, (5ULL << 32) | 9, 0) == 0 && pg_a == 7 && pg_b == 9);
      pg_calls = 0;
      check("setpgid_negative_pid_einval_backend_not_called", call(AX_SYS_setpgid, (uint64_t)-1, 0, 0) == -AX_EINVAL && call(AX_SYS_setpgid, 0xFFFFFFFFULL, 0, 0) == -AX_EINVAL && pg_calls == 0);
      check("setpgid_negative_pgid_einval_backend_not_called", call(AX_SYS_setpgid, 0, (uint64_t)-1, 0) == -AX_EINVAL && call(AX_SYS_setpgid, 0, 0x80000000ULL, 0) == -AX_EINVAL && pg_calls == 0);
      pg_ret = -AX_ESRCH; check("setpgid_backend_esrch_passthrough", call(AX_SYS_setpgid, 99, 0, 0) == -AX_ESRCH);
      pg_ret = -AX_EPERM; check("setpgid_backend_eperm_passthrough", call(AX_SYS_setpgid, 99, 0, 0) == -AX_EPERM);
      pg_ret = 5; check("setpgid_positive_result_is_backend_bug_einval", call(AX_SYS_setpgid, 1, 1, 0) == -AX_EINVAL);
      pg_ret = -4096; check("setpgid_below_minus_4095_einval", call(AX_SYS_setpgid, 1, 1, 0) == -AX_EINVAL);
      pg_ret = 3141; pg_calls = 0;
      check("getpgid_returns_the_id", call(AX_SYS_getpgid, 0, 0, 0) == 3141 && pg_a == 0 && pg_calls == 1);
      check("getpgid_pid_sign_extended_from_32_bits", call(AX_SYS_getpgid, (1ULL << 32) | 42, 0, 0) == 3141 && pg_a == 42);
      pg_calls = 0;
      check("getpgid_negative_pid_esrch_backend_not_called", call(AX_SYS_getpgid, (uint64_t)-1, 0, 0) == -AX_ESRCH && call(AX_SYS_getpgid, 0x80000000ULL, 0, 0) == -AX_ESRCH && pg_calls == 0);
      pg_ret = -AX_ESRCH; check("getpgid_unknown_pid_backend_esrch", call(AX_SYS_getpgid, 999999999, 0, 0) == -AX_ESRCH);
      pg_ret = -4096; check("getpgid_result_below_4095_einval", call(AX_SYS_getpgid, 1, 0, 0) == -AX_EINVAL);
      pg_ret = 2718; check("getpgrp_returns_the_id", call(AX_SYS_getpgrp, 0, 0, 0) == 2718);
      check("setsid_returns_the_new_sid", call(AX_SYS_setsid, 0, 0, 0) == 2718);
      pg_ret = -AX_EPERM; check("setsid_backend_eperm_passthrough", call(AX_SYS_setsid, 0, 0, 0) == -AX_EPERM);
      pg_ret = 77; pg_calls = 0;
      check("getsid_returns_the_id_pid_decoded", call(AX_SYS_getsid, (3ULL << 32) | 8, 0, 0) == 77 && pg_a == 8);
      check("getsid_negative_pid_esrch_backend_not_called", call(AX_SYS_getsid, (uint64_t)-1, 0, 0) == -AX_ESRCH && pg_calls == 1);
      pg_ret = -514; check("getsid_restart_code_reaches_guard_eintr", call(AX_SYS_getsid, 1, 0, 0) == -AX_EINTR);
      ax_syscall_init(&ops);
    }
    /* ---- c4: kill / tkill / tgkill ---- */
    {
      check("kill_family_null_slots_enosys", call(AX_SYS_kill, 1, 0, 0) == -AX_ENOSYS && call(AX_SYS_tkill, 1, 0, 0) == -AX_ENOSYS && call(AX_SYS_tgkill, 1, 1, 0) == -AX_ENOSYS);
      ax_syscall_ops_t ok_ = ops; ok_.kill = f_kill; ok_.tkill = f_tkill; ok_.tgkill = f_tgkill; ax_syscall_init(&ok_);
      k_ret = 0; k_calls = 0;
      check("kill_ids_and_sig_reach_backend_exactly", call(AX_SYS_kill, 123, 15, 0) == 0 && k_a == 123 && k_b == 15 && k_calls == 1);
      check("kill_sig0_existence_probe_reaches_backend", call(AX_SYS_kill, 123, 0, 0) == 0 && k_b == 0 && k_calls == 2);
      check("kill_sig64_ok", call(AX_SYS_kill, 1, 64, 0) == 0 && k_b == 64);
      k_calls = 0;
      check("kill_sig65_einval_backend_not_called", call(AX_SYS_kill, 1, 65, 0) == -AX_EINVAL && k_calls == 0);
      check("kill_sig_minus1_einval", call(AX_SYS_kill, 1, (uint64_t)-1, 0) == -AX_EINVAL && call(AX_SYS_kill, 1, 0xFFFFFFFFULL, 0) == -AX_EINVAL && k_calls == 0);
      check("kill_sig_high_bits_ignored_2p32_is_sig0", call(AX_SYS_kill, 1, 1ULL << 32, 0) == 0 && k_b == 0);
      check("kill_pid_high_bits_ignored_sign_extended", call(AX_SYS_kill, (1ULL << 32) | 77, 9, 0) == 0 && k_a == 77);
      k_calls = 0;
      check("kill_group_pids_pass_through_0_minus1_minus5", call(AX_SYS_kill, 0, 0, 0) == 0 && k_a == 0 && call(AX_SYS_kill, (uint64_t)-1, 0, 0) == 0 && k_a == -1 && call(AX_SYS_kill, (uint64_t)-5, 0, 0) == 0 && k_a == -5 && k_calls == 3);
      k_calls = 0;
      check("kill_int_min_pid_esrch_backend_not_called", call(AX_SYS_kill, 0x80000000ULL, 0, 0) == -AX_ESRCH && call(AX_SYS_kill, (uint64_t)INT32_MIN, 0, 0) == -AX_ESRCH && k_calls == 0);
      k_ret = -AX_EPERM; check("kill_backend_eperm_passthrough", call(AX_SYS_kill, 1, 9, 0) == -AX_EPERM);
      k_ret = -AX_ESRCH; check("kill_backend_esrch_passthrough", call(AX_SYS_kill, 999999999, 0, 0) == -AX_ESRCH);
      k_ret = 1; check("kill_positive_result_backend_bug_einval", call(AX_SYS_kill, 1, 0, 0) == -AX_EINVAL);
      k_ret = -4096; check("kill_result_below_4095_einval", call(AX_SYS_kill, 1, 0, 0) == -AX_EINVAL);
      k_ret = 0; k_calls = 0;
      check("tkill_reaches_backend", call(AX_SYS_tkill, 55, 10, 0) == 0 && k_a == 55 && k_b == 10 && k_calls == 1);
      check("tkill_tid_0_and_minus1_einval_backend_not_called", call(AX_SYS_tkill, 0, 0, 0) == -AX_EINVAL && call(AX_SYS_tkill, (uint64_t)-1, 0, 0) == -AX_EINVAL && k_calls == 1);
      check("tkill_sig65_einval", call(AX_SYS_tkill, 55, 65, 0) == -AX_EINVAL && k_calls == 1);
      check("tkill_tid_sign_extended_from_32_bits", call(AX_SYS_tkill, (1ULL << 32) | 6, 0, 0) == 0 && k_a == 6);
      k_calls = 0;
      check("tgkill_reaches_backend", ({ ax_syscall_frame_t g; memset(&g, 0, sizeof g); g.nr = AX_SYS_tgkill; g.arg[0] = 10; g.arg[1] = 11; g.arg[2] = 12; ax_syscall_dispatch(&g) == 0; }) && k_a == 10 && k_b == 11 && k_c == 12 && k_calls == 1);
      #define TGK(a, b, c) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_tgkill; g_.arg[0] = (a); g_.arg[1] = (b); g_.arg[2] = (c); ax_syscall_dispatch(&g_); })
      check("tgkill_tgid_0_or_minus1_einval", TGK(0, 5, 0) == -AX_EINVAL && TGK((uint64_t)-1, 5, 0) == -AX_EINVAL && k_calls == 1);
      check("tgkill_tid_0_or_minus1_einval", TGK(5, 0, 0) == -AX_EINVAL && TGK(5, (uint64_t)-1, 0) == -AX_EINVAL && k_calls == 1);
      check("tgkill_sig65_and_minus1_einval", TGK(5, 5, 65) == -AX_EINVAL && TGK(5, 5, (uint64_t)-1) == -AX_EINVAL && k_calls == 1);
      k_ret = -AX_ESRCH; check("tgkill_wrong_tgid_tid_pair_backend_esrch", TGK(5, 6, 0) == -AX_ESRCH && k_calls == 2);
      k_ret = -514; check("tgkill_restart_code_reaches_guard_eintr", TGK(5, 6, 0) == -AX_EINTR);
      #undef TGK
      ax_syscall_init(&ops);
    }
    /* ---- c5: staged rt_sigaction / rt_sigprocmask backends (replace the internal accept-and-ignore code completely) ---- */
    {
      w11_rt_sigaction_t t1 = b_sigaction; w11_rt_sigprocmask_t t2 = b_sigprocmask;   /* typed exactly as W11's adapters */
      ax_syscall_ops_t oS = ops; oS.rt_sigaction = t1; oS.rt_sigprocmask = t2; ax_syscall_init(&oS);
      #define SAF(sig, act, old, sz) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigaction; g_.arg[0] = (sig); g_.arg[1] = (act); g_.arg[2] = (old); g_.arg[3] = (sz); ax_syscall_dispatch(&g_); })
      #define SMF(how, set, old, sz) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigprocmask; g_.arg[0] = (how); g_.arg[1] = (set); g_.arg[2] = (old); g_.arg[3] = (sz); ax_syscall_dispatch(&g_); })
      memset(sa_store, 0, sizeof sa_store); sa_ret = 0; sa_calls = 0;
      uint64_t act[4] = { 0x1111, 0x04000000, 0x2222, 0x8000000000000001ULL };
      memcpy(um + 3100, act, 32); memset(um + 3200, 0xFF, 40);
      check("sigaction_backend_replaces_internal_old_is_backend_data", SAF(10, UBASE + 3100, UBASE + 3200, 8) == 0 && sa_calls == 1 && sa_sig == 10 && !sa_new_null && !sa_old_null && sa_size == 8);
      check("sigaction_backend_sees_exact_new_action", memcmp(&sa_seen, act, 32) == 0);
      check("sigaction_old_untouched_first_time_zero_from_backend", ({ uint8_t z[32] = {0}; memcmp(um + 3200, z, 32) == 0; }) && um[3232] == 0xFF);
      memset(um + 3200, 0xFF, 40);
      check("sigaction_query_returns_the_installed_action_exactly", SAF(10, 0, UBASE + 3200, 8) == 0 && memcmp(um + 3200, act, 32) == 0 && sa_new_null && !sa_old_null && um[3232] == 0xFF);
      check("sigaction_install_only_old_pointer_absent_is_NULL", SAF(11, UBASE + 3100, 0, 8) == 0 && !sa_new_null && sa_old_null);
      check("sigaction_no_pointers_both_NULL", SAF(12, 0, 0, 8) == 0 && sa_new_null && sa_old_null);
      sa_calls = 0;
      check("sigaction_size_4_and_16_einval_backend_not_called", SAF(10, 0, 0, 4) == -AX_EINVAL && SAF(10, 0, 0, 16) == -AX_EINVAL && sa_calls == 0);
      check("sigaction_sig_0_65_minus1_einval_backend_not_called", SAF(0, 0, 0, 8) == -AX_EINVAL && SAF(65, 0, 0, 8) == -AX_EINVAL && SAF(0xFFFFFFFFULL, 0, 0, 8) == -AX_EINVAL && sa_calls == 0);
      check("sigaction_sig_int32_high_bits_ignored_backend_sees_10", SAF((1ULL << 32) | 10, 0, 0, 8) == 0 && sa_sig == 10 && sa_calls == 1);
      check("sigaction_sig9_sig19_with_new_action_einval_backend_not_called", SAF(9, UBASE + 3100, 0, 8) == -AX_EINVAL && SAF(19, UBASE + 3100, 0, 8) == -AX_EINVAL && sa_calls == 1);
      check("sigaction_sig9_query_only_reaches_backend", SAF(9, 0, UBASE + 3200, 8) == 0 && sa_calls == 2 && sa_sig == 9 && sa_new_null);
      check("sigaction_unmapped_new_action_efault_backend_not_called", SAF(10, 8, 0, 8) == -AX_EFAULT && sa_calls == 2);
      sa_ret = -AX_EINVAL; memset(um + 3200, 0xAB, 32);
      check("sigaction_backend_error_passthrough_old_not_copied_out", SAF(10, 0, UBASE + 3200, 8) == -AX_EINVAL && um[3200] == 0xAB && um[3231] == 0xAB);
      sa_ret = 5; check("sigaction_positive_result_backend_bug_einval", SAF(10, 0, 0, 8) == -AX_EINVAL);
      sa_ret = -514; check("sigaction_restart_code_reaches_guard_eintr", SAF(10, 0, 0, 8) == -AX_EINTR);
      sa_ret = 0; memset(sa_store, 0, sizeof sa_store); sa_calls = 0;
      check("sigaction_old_unmapped_efault_after_backend_ran_action_stays_installed", SAF(13, UBASE + 3100, 8, 8) == -AX_EFAULT && sa_calls == 1 && sa_store[13].handler == 0x1111);
      /* sigprocmask */
      sm_ret = 0; sm_calls = 0; sm_mask = 0xF0;
      uint64_t ms = 0x8000000000000001ULL; memcpy(um + 3300, &ms, 8); memset(um + 3400, 0xFF, 16);
      check("sigprocmask_backend_replaces_internal_old_is_backend_data", SMF(0, UBASE + 3300, UBASE + 3400, 8) == 0 && sm_calls == 1 && sm_how == 0 && sm_set_seen == ms && sm_size == 8 && ({ uint64_t o; memcpy(&o, um + 3400, 8); o == 0xF0; }) && um[3408] == 0xFF);
      check("sigprocmask_backend_applied_block", sm_mask == (0xF0ULL | ms));
      check("sigprocmask_setmask_how_2", SMF(2, UBASE + 3300, 0, 8) == 0 && sm_how == 2 && sm_mask == ms && sm_old_null);
      check("sigprocmask_query_only_set_NULL", SMF(0, 0, UBASE + 3400, 8) == 0 && sm_set_null && !sm_old_null && ({ uint64_t o; memcpy(&o, um + 3400, 8); o == ms; }));
      check("sigprocmask_no_pointers_both_NULL", SMF(0, 0, 0, 8) == 0 && sm_set_null && sm_old_null);
      sm_calls = 0;
      check("sigprocmask_size_4_16_einval_backend_not_called_even_with_NULL_pointers", SMF(0, 0, 0, 4) == -AX_EINVAL && SMF(0, UBASE + 3300, 0, 16) == -AX_EINVAL && sm_calls == 0);
      check("sigprocmask_bad_how_with_set_einval_backend_not_called", SMF(3, UBASE + 3300, 0, 8) == -AX_EINVAL && SMF(0xFFFFFFFFULL, UBASE + 3300, 0, 8) == -AX_EINVAL && sm_calls == 0);
      check("sigprocmask_bad_how_without_set_reaches_backend", SMF(9, 0, UBASE + 3400, 8) == 0 && sm_calls == 1 && sm_how == 9);
      check("sigprocmask_how_int32_high_bits_ignored", SMF((1ULL << 32) | 2, UBASE + 3300, 0, 8) == 0 && sm_how == 2);
      check("sigprocmask_unmapped_set_efault_backend_not_called", SMF(0, 8, 0, 8) == -AX_EFAULT && sm_calls == 2);
      sm_ret = -AX_EINVAL; memset(um + 3400, 0xAB, 8);
      check("sigprocmask_backend_error_passthrough_old_not_copied_out", SMF(0, UBASE + 3300, UBASE + 3400, 8) == -AX_EINVAL && um[3400] == 0xAB);
      sm_ret = 3; check("sigprocmask_positive_result_backend_bug_einval", SMF(0, 0, 0, 8) == -AX_EINVAL);
      sm_ret = -513; check("sigprocmask_restart_code_reaches_guard_eintr", SMF(0, 0, 0, 8) == -AX_EINTR);
      sm_ret = 0; check("sigprocmask_old_unmapped_efault", SMF(0, 0, 8, 8) == -AX_EFAULT);
      ax_syscall_init(&ops);
      check("sigaction_null_slot_uses_internal_zero_fill", ({ memset(um + 3200, 0xFF, 40); SAF(10, 0, UBASE + 3200, 8) == 0 && um[3200] == 0 && um[3231] == 0 && um[3232] == 0xFF; }));
      #undef SAF
      #undef SMF
    }
    /* ---- c6: rt_sigsuspend ---- */
    {
      #define SSF(p, sz) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigsuspend; g_.arg[0] = (p); g_.arg[1] = (sz); ax_syscall_dispatch(&g_); })
      check("sigsuspend_null_slot_enosys", SSF(UBASE + 3500, 8) == -AX_ENOSYS);
      ax_syscall_ops_t o6s = ops; o6s.rt_sigsuspend = b_sigsuspend; ax_syscall_init(&o6s);
      uint64_t mk = 0x4000000000000002ULL; memcpy(um + 3500, &mk, 8);
      ss_calls = 0; ss_ret = -AX_EINTR;
      check("sigsuspend_mask_reaches_backend_exactly_size_8", SSF(UBASE + 3500, 8) == -AX_EINTR && ss_calls == 1 && ss_mask_seen == mk && ss_size == 8 && !ss_null);
      check("sigsuspend_size_4_and_16_einval_backend_not_called", SSF(UBASE + 3500, 4) == -AX_EINVAL && SSF(UBASE + 3500, 16) == -AX_EINVAL && SSF(UBASE + 3500, 0) == -AX_EINVAL && ss_calls == 1);
      check("sigsuspend_size_checked_before_pointer", SSF(8, 4) == -AX_EINVAL && ss_calls == 1);
      check("sigsuspend_bad_pointer_efault_backend_not_called", SSF(8, 8) == -AX_EFAULT && ss_calls == 1);
      check("sigsuspend_null_pointer_efault_backend_never_sees_null", SSF(0, 8) == -AX_EFAULT && ss_calls == 1);
      ss_ret = -514; check("sigsuspend_erestartnohand_becomes_eintr_in_guard", SSF(UBASE + 3500, 8) == -AX_EINTR);
      ss_ret = -512; check("sigsuspend_erestartsys_becomes_eintr_in_guard", SSF(UBASE + 3500, 8) == -AX_EINTR);
      ss_ret = -AX_EINVAL; check("sigsuspend_backend_einval_passthrough", SSF(UBASE + 3500, 8) == -AX_EINVAL);
      ss_ret = 4; check("sigsuspend_positive_result_backend_bug_einval", SSF(UBASE + 3500, 8) == -AX_EINVAL);
      ss_ret = -4096; check("sigsuspend_result_below_4095_einval", SSF(UBASE + 3500, 8) == -AX_EINVAL);
      ax_syscall_init(&ops);
      #undef SSF
    }
    /* ---- usercheck follow-up: a RANGE-check EFAULT (arch copy never entered) vs a FAULT inside the copy (in range, unmapped) ----
     * Pointers below AX_USER_MIN (0x10000) are rejected by the shared predicate BEFORE the arch copy op; 0x400000 is in range but unmapped
     * in the fake, so the fake copy is entered and faults. Each class is run with both; the counters prove which path produced the EFAULT. */
    {
      ax_syscall_ops_t oc = ops; oc.rt_sigsuspend = b_sigsuspend; ax_syscall_init(&oc);
      #define LOWP 0x5000ULL
      #define MIDP 0x400000ULL
      #define CLASS(nm, EXPR_AT) do { \
          uint64_t P_; int c0, f0, ok_; \
          P_ = 8;    c0 = cp_calls; f0 = cp_faults; ok_ = ((EXPR_AT(P_)) == -AX_EFAULT) && cp_calls == c0 && cp_faults == f0; check("range_efault_before_arch_copy_" nm "_ptr8", ok_); \
          P_ = LOWP; c0 = cp_calls; f0 = cp_faults; ok_ = ((EXPR_AT(P_)) == -AX_EFAULT) && cp_calls == c0 && cp_faults == f0; check("range_efault_before_arch_copy_" nm "_ptr0x5000", ok_); \
          P_ = MIDP; c0 = cp_calls; f0 = cp_faults; ok_ = ((EXPR_AT(P_)) == -AX_EFAULT) && cp_calls > c0 && cp_faults == f0 + 1; check("copy_fault_efault_via_arch_copy_" nm "_ptr0x400000", ok_); \
      } while (0)
      #define E_WRITE(P) call(AX_SYS_write, 1, (P), 4)
      #define E_READ(P) call(AX_SYS_read, 0, (P), 3)
      #define E_GETRANDOM(P) call(AX_SYS_getrandom, (P), 8, 0)
      #define E_PIPE(P) call(AX_SYS_pipe, (P), 0, 0)
      #define E_FSTAT(P) call(AX_SYS_fstat, 1, (P), 0)
      #define E_SIGSUSPEND(P) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigsuspend; g_.arg[0] = (P); g_.arg[1] = 8; ax_syscall_dispatch(&g_); })
      #define E_SIGACT_NEW(P) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigaction; g_.arg[0] = 10; g_.arg[1] = (P); g_.arg[3] = 8; ax_syscall_dispatch(&g_); })
      #define E_SIGMASK_SET(P) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigprocmask; g_.arg[0] = 0; g_.arg[1] = (P); g_.arg[3] = 8; ax_syscall_dispatch(&g_); })
      #define E_SIGMASK_OLD(P) ({ ax_syscall_frame_t g_; memset(&g_, 0, sizeof g_); g_.nr = AX_SYS_rt_sigprocmask; g_.arg[0] = 0; g_.arg[2] = (P); g_.arg[3] = 8; ax_syscall_dispatch(&g_); })
      CLASS("write_copy_from", E_WRITE);
      CLASS("read_copy_to", E_READ);
      CLASS("getrandom_copy_to", E_GETRANDOM);
      CLASS("pipe_copy_to", E_PIPE);
      CLASS("fstat_copy_to", E_FSTAT);
      CLASS("rt_sigsuspend_mask_copy_from", E_SIGSUSPEND);
      CLASS("rt_sigaction_new_copy_from", E_SIGACT_NEW);
      CLASS("rt_sigprocmask_set_copy_from", E_SIGMASK_SET);
      CLASS("rt_sigprocmask_old_copy_to", E_SIGMASK_OLD);
      #undef CLASS
      ax_syscall_init(&ops);
    }
    check("getppid_without_backend_enosys", call(AX_SYS_getppid, 0, 0, 0) == -AX_ENOSYS);
    printf("AXV-TEST END syscall pass=%d fail=%d skip=0\n", pass, fail);
    return fail != 0;
}
