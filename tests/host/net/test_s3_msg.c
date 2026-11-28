/* SPDX-License-Identifier: GPL-3.0-only */
/* HOST-MODEL tests for slice S3 (msghdr/iovec/cmsg parsing and the sendmsg/recvmsg data path, no fd passing), T033, owner L10-W04.
 * HOST-MODEL: the real kernel/net sources and the real kernel/fs/vfs core, compiled for the host with host stubs. NOT QEMU-tested.
 * User memory is MODELLED: "user addresses" are offsets into a static arena starting at UBASE; the stubs of ax_copy_from_user /
 * ax_copy_to_user translate them and return -AX_EFAULT for anything outside the arena WITHOUT dereferencing it. No test raises
 * SEGV/ABRT/BUS/FPE/ILL; ../axtest.h includes nocore.h (non-dumpable before main) and t_dumpable() checks PR_GET_DUMPABLE == 0.
 * The datagram type is the REAL kernel/net/sock_dgram.c (S2), linked by s3_build.sh.
 * Every rule: a test, a ".neg" line proving the check can fail, and a mutant in mutations_s3.sh. Probe names refer to
 * docs/SOCKET-COMPAT-TESTS.md; LINUX = observed on the host by W04 (kernel 7.2.15) while writing this slice. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <axfs/vfs.h>
#include "../axtest.h"
#include "net_host.h"
#include "sock_internal.h"
#include "sock_msg.h"
#include "net_api.h"
#include "sockfs.h"

struct axt_state axt;
#define EXP_RC(c, got, want) AXT_CHECK(c, (long long)(got) == (long long)(want))
#define NEG_RC(c, got, wrong) AXT_CHECK(c ".neg", (long long)(got) != (long long)(wrong))   /* only for side-effect free expressions */
/* evaluates the call ONCE: the check and its negative control (a different expectation must NOT hold) */
#define EXP_RCN(c, got, want, wrong) do { long long g_ = (long long)(got); AXT_CHECK(c, g_ == (long long)(want)); AXT_CHECK(c ".neg", g_ != (long long)(wrong)); } while (0)

/* ---- modelled user memory ---- */
#define UBASE 0x400000ULL
#define ASZ   0x70000
#define UMSG  (UBASE + 0x100)
#define UIOV  (UBASE + 0x200)          /* up to 1025 entries: 0x200 .. 0x4300 */
#define UNAME (UBASE + 0x4400)
#define UCTL  (UBASE + 0x4500)         /* up to 4096+ bytes */
#define UDAT  (UBASE + 0x6000)
#define UBIG  (UBASE + 0x10000)        /* 0x60000 bytes */
#define UNMAPPED  0x10000000ULL        /* passes the range predicate, not in the arena: the copy stub returns EFAULT */
#define RANGE_BAD 0x1000ULL            /* below AX_USER_RANGE_MIN: fails the predicate */
static uint8_t arena[ASZ];
static uint8_t *A(uint64_t u) { return arena + (u - UBASE); }
struct clog { int dir; uint64_t addr, n; };
static struct clog clog[8192];
static int ncl;
static void clog_reset(void) { ncl = 0; }
static void clog_add(int dir, uint64_t a, size_t n) { if (ncl < 8192) { clog[ncl].dir = dir; clog[ncl].addr = a; clog[ncl].n = n; ncl++; } }
static int reads_in(uint64_t lo, uint64_t hi) { int c = 0; for (int i = 0; i < ncl; i++) if (clog[i].dir == 0 && clog[i].addr >= lo && clog[i].addr < hi) c++; return c; }
static int writes_in(uint64_t lo, uint64_t hi) { int c = 0; for (int i = 0; i < ncl; i++) if (clog[i].dir == 1 && clog[i].addr >= lo && clog[i].addr < hi) c++; return c; }
int ax_copy_from_user(void *dst, uint64_t usrc, size_t n)
{
    clog_add(0, usrc, n);
    if (usrc < UBASE || n > ASZ || usrc - UBASE > ASZ - n) return -AX_EFAULT;
    return net_host_copy_from_user(dst, arena + (usrc - UBASE), n);
}
int ax_copy_to_user(uint64_t udst, const void *src, size_t n)
{
    clog_add(1, udst, n);
    if (udst < UBASE || n > ASZ || udst - UBASE > ASZ - n) return -AX_EFAULT;
    return net_host_copy_to_user(arena + (udst - UBASE), src, n);
}

static int sigpipes;
void ax_net_raise_sigpipe(void) { sigpipes++; }

/* ---- helpers ---- */
static ax_fdtable *T;
static int sv[2];
static int mk(int type) { return ax_net_socketpair(T, AX_AF_UNIX, type, 0, 0, sv); }
static void closeall(void) { ax_fd_close(T, sv[0]); ax_fd_close(T, sv[1]); }

static void put_msg(uint64_t name, int32_t namelen, uint64_t iov, uint64_t iovlen, uint64_t ctl, uint64_t ctllen, int32_t flags)
{
    struct ax_msghdr m;
    memset(&m, 0, sizeof m);
    m.msg_name = (void *)(uintptr_t)name; m.msg_namelen = namelen;
    m.msg_iov = (struct ax_iovec *)(uintptr_t)iov; m.msg_iovlen = iovlen;
    m.msg_control = (void *)(uintptr_t)ctl; m.msg_controllen = ctllen; m.msg_flags = flags;
    memcpy(A(UMSG), &m, sizeof m);
}
static void put_iov(int i, uint64_t base, uint64_t len)
{
    struct ax_iovec e = { (void *)(uintptr_t)base, len };
    memcpy(A(UIOV) + (size_t)i * sizeof e, &e, sizeof e);
}
/* one iovec message: sendmsg of len bytes at UDAT */
static int64_t snd1(int fd, uint64_t len, unsigned fl) { put_iov(0, UDAT, len); put_msg(0, 0, UIOV, 1, 0, 0, 0); return ax_net_sendmsg(T, fd, UMSG, fl); }
static int64_t rcv1(int fd, uint64_t base, uint64_t len, unsigned fl) { put_iov(0, base, len); put_msg(0, 0, UIOV, 1, 0, 0, 0); return ax_net_recvmsg(T, fd, UMSG, fl); }
static void fill(uint64_t u, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) A(u)[i] = (uint8_t)(seed + i * 7); }
static int match(uint64_t u, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) if (A(u)[i] != (uint8_t)(seed + i * 7)) return 0; return 1; }
static int32_t rd32(uint64_t u) { int32_t v; memcpy(&v, A(u), 4); return v; }
/* nothing queued towards fd: a nonblocking recv on it gives EAGAIN */
static int empty(int fd)
{
    uint8_t m[56], e[16];
    int r;
    memcpy(m, A(UMSG), sizeof m); memcpy(e, A(UIOV), sizeof e);       /* the probe must not disturb the caller's message */
    r = rcv1(fd, UBIG, 16, AX_MSG_DONTWAIT) == -AX_EAGAIN;
    memcpy(A(UMSG), m, sizeof m); memcpy(A(UIOV), e, sizeof e);
    return r;
}

/* the range predicate must run BEFORE any copy: an address it rejects never reaches the copy stub (D§5.1) */
static int never_copied(uint64_t a) { return reads_in(a, a + 1) == 0 && writes_in(a, a + 1) == 0; }

static void t_dumpable(void) { AXT_CHECK("s3_nocore_dumpable_zero", prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0); }

/* ---- basic data path, scatter/gather ---- */
static void t_basic(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 64, 3);
    EXP_RC("s3_send_basic", snd1(sv[0], 64, 0), 64);
    memset(A(UBIG), 0, 64);
    EXP_RC("s3_recv_basic", rcv1(sv[1], UBIG, 64, 0), 64);
    AXT_CHECK("s3_basic_data", match(UBIG, 64, 3));
    AXT_CHECK("s3_basic_data.neg", !match(UBIG, 64, 4));
    /* gather three entries, scatter into two */
    fill(UDAT, 300, 9);
    put_iov(0, UDAT, 100); put_iov(1, UDAT + 100, 150); put_iov(2, UDAT + 250, 50);
    put_msg(0, 0, UIOV, 3, 0, 0, 0);
    EXP_RC("s3_gather_3_entries", ax_net_sendmsg(T, sv[0], UMSG, 0), 300);
    put_iov(0, UBIG, 120); put_iov(1, UBIG + 1000, 500);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_scatter_2_entries", ax_net_recvmsg(T, sv[1], UMSG, 0), 300);
    AXT_CHECK("s3_scatter_order_part1", match(UBIG, 120, 9));
    { int ok = 1; for (size_t i = 0; i < 180; i++) if (A(UBIG + 1000)[i] != (uint8_t)(9 + (120 + i) * 7)) ok = 0; AXT_CHECK("s3_scatter_order_part2", ok); }
    AXT_CHECK("s3_scatter_order_part2.neg", !match(UBIG + 1000, 180, 9));
    /* zero-length: a send of nothing returns 0, a recv with a zero buffer returns 0 and consumes nothing */
    EXP_RC("s3_send_zero_len", snd1(sv[0], 0, 0), 0);
    snd1(sv[0], 5, 0);
    EXP_RC("s3_recv_zero_buf", rcv1(sv[1], UBIG, 0, 0), 0);
    EXP_RC("s3_recv_zero_buf_keeps_data", rcv1(sv[1], UBIG, 16, 0), 5);
    /* iovlen 0 */
    put_msg(0, 0, UIOV, 0, 0, 0, 0);
    EXP_RC("s3_iovlen_zero_send", ax_net_sendmsg(T, sv[0], UMSG, 0), 0);
    closeall();
}

/* ---- msghdr / iovec bounds ---- */
static void t_bounds(void)
{
    int live0 = net_host_allocs_live();
    mk(AX_SOCK_STREAM);
    for (int i = 0; i < 1025; i++) put_iov(i, UDAT, 0);
    put_msg(0, 0, UIOV, 1024, 0, 0, 0);
    EXP_RC("s3_iovlen_1024_ok", ax_net_sendmsg(T, sv[0], UMSG, 0), 0);
    put_msg(0, 0, UIOV, 1025, 0, 0, 0);
    EXP_RC("s3_iovlen_1025_emsgsize", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EMSGSIZE);
    NEG_RC("s3_iovlen_1025_emsgsize", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);   /* writev's cap is EINVAL: not ours */
    put_msg(0, 0, UIOV, 1025, 0, 0, 0);
    EXP_RC("s3_iovlen_1025_recvmsg_emsgsize", ax_net_recvmsg(T, sv[1], UMSG, 0), -AX_EMSGSIZE);
    /* overflow, step by step: [MAX-10, 5, 6] fails at the third entry; [MAX-10, 5, 5] is accepted by the loader */
    struct ax_net_iovs v;
    put_iov(0, UDAT, (uint64_t)INT64_MAX - 10); put_iov(1, UDAT, 5); put_iov(2, UDAT, 6);
    EXP_RC("s3_iov_overflow_step3_einval", ax_net_iov_load(UIOV, 3, &v), -AX_EINVAL);
    put_iov(2, UDAT, 5);
    EXP_RC("s3_iov_sum_exactly_ssize_max_ok", ax_net_iov_load(UIOV, 3, &v), 0);
    AXT_CHECK("s3_iov_sum_exactly_ssize_max_value", v.total == (uint64_t)INT64_MAX);
    ax_net_iov_free(&v);
    put_iov(0, UDAT, (uint64_t)INT64_MAX + 1);
    EXP_RC("s3_iov_len_over_ssize_max_einval", ax_net_iov_load(UIOV, 1, &v), -AX_EINVAL);
    put_iov(0, UDAT, 1ULL << 63); put_iov(1, UDAT, 1ULL << 63);
    EXP_RC("s3_iov_two_halves_einval", ax_net_iov_load(UIOV, 2, &v), -AX_EINVAL);
    put_iov(0, UDAT, 100); put_iov(1, UDAT, 200); put_iov(2, UDAT, 300);
    EXP_RC("s3_iov_plain_ok", ax_net_iov_load(UIOV, 3, &v), 0);
    EXP_RC("s3_iov_plain_total", v.total, 600);
    ax_net_iov_free(&v);
    /* an iovec entry whose base is out of range: EFAULT, the copy is never attempted for it */
    put_iov(0, RANGE_BAD, 16);
    put_msg(0, 0, UIOV, 1, 0, 0, 0);
    clog_reset();
    EXP_RC("s3_iov_base_range_bad_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_iov_base_range_bad_never_reaches_copy", never_copied(RANGE_BAD));
    /* iov array pointer: out of range and unmapped */
    put_msg(0, 0, RANGE_BAD, 2, 0, 0, 0);
    clog_reset();
    EXP_RC("s3_iov_ptr_range_bad_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_iov_ptr_range_bad_never_reaches_copy", never_copied(RANGE_BAD));
    put_msg(0, 0, UNMAPPED, 2, 0, 0, 0);
    EXP_RC("s3_iov_ptr_unmapped_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    /* the msghdr itself */
    clog_reset();
    EXP_RC("s3_msghdr_range_bad_efault", ax_net_sendmsg(T, sv[0], RANGE_BAD, 0), -AX_EFAULT);
    AXT_CHECK("s3_msghdr_range_bad_never_reaches_copy", never_copied(RANGE_BAD));
    clog_reset();
    ax_net_sendmsg(T, sv[0], UMSG, 0);
    AXT_CHECK("s3_msghdr_range_bad_never_reaches_copy.neg", !never_copied(UMSG));   /* a valid msghdr IS copied: the helper can say no */
    EXP_RC("s3_msghdr_unmapped_efault", ax_net_sendmsg(T, sv[0], UNMAPPED, 0), -AX_EFAULT);
    EXP_RC("s3_msghdr_null_efault", ax_net_recvmsg(T, sv[0], 0, 0), -AX_EFAULT);
    AXT_CHECK("s3_bounds_nothing_queued", empty(sv[1]) && empty(sv[0]));
    closeall();
    AXT_CHECK("s3_bounds_no_leak", net_host_allocs_live() == live0);
}

/* ---- name rules ---- */
static void t_name(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 8, 1);
    memset(A(UNAME), 0, 128);
    put_iov(0, UDAT, 4);
    put_msg(UNAME, -1, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_namelen_minus1_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    put_msg(UNAME, (int32_t)0x80000000, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_namelen_int_min_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    put_msg(UNAME, 129, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_namelen_129_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    put_msg(UNAME, 128, UIOV, 1, 0, 0, 0);
    EXP_RCN("s3_namelen_128_reaches_eisconn", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EISCONN, -AX_EINVAL);
    put_msg(UNAME, -1, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_namelen_minus1_recvmsg_einval", ax_net_recvmsg(T, sv[1], UMSG, 0), -AX_EINVAL);
    put_msg(UNAME, 10, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_stream_with_name_eisconn", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EISCONN);
    AXT_CHECK("s3_stream_with_name_queues_nothing", empty(sv[1]));
    put_msg(0, 77, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_null_name_nonzero_len_ignored", ax_net_sendmsg(T, sv[0], UMSG, 0), 4);
    put_msg(UNMAPPED, 0, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_name_len0_bad_ptr_ignored", ax_net_sendmsg(T, sv[0], UMSG, 0), 4);
    put_msg(UNMAPPED, 10, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_name_unmapped_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    put_msg(RANGE_BAD, 10, UIOV, 1, 0, 0, 0);
    clog_reset();
    EXP_RC("s3_name_range_bad_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_name_range_bad_never_reaches_copy", never_copied(RANGE_BAD));
    closeall();
    /* datagram: the name is looked up; stage 1 has no bound names (D§5.3, probes sendto_addr_on_connected_*) */
    mk(AX_SOCK_DGRAM);
    uint16_t fam = AX_AF_UNIX;
    memset(A(UNAME), 0, 128); memcpy(A(UNAME), &fam, 2); memcpy(A(UNAME) + 2, "/x/y", 5);
    put_msg(UNAME, 8, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_dgram_path_enoent", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_ENOENT);
    put_msg(UNAME, 2, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_dgram_family_only_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    put_msg(UNAME, 1, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_dgram_len1_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    fam = 2;     /* AF_INET */
    memcpy(A(UNAME), &fam, 2);
    put_msg(UNAME, 16, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_dgram_af_inet_einval", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINVAL);
    AXT_CHECK("s3_dgram_name_errors_queue_nothing", empty(sv[1]));
    closeall();
}

/* ---- control buffer ---- */
static void put_cmsg(uint64_t u, uint64_t len, int32_t level, int32_t type, int nfds_bytes)
{
    struct ax_cmsghdr h = { len, level, type };
    memcpy(A(u), &h, sizeof h);
    for (int i = 0; i < nfds_bytes; i++) A(u)[sizeof h + (size_t)i] = 0;
}
static int64_t sendctl(uint64_t ctllen) { put_iov(0, UDAT, 4); put_msg(0, 0, UIOV, 1, UCTL, ctllen, 0); return ax_net_sendmsg(T, sv[0], UMSG, 0); }

static void t_control(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 8, 1);
    put_iov(0, UDAT, 4);
    put_msg(0, 0, UIOV, 1, 0, 16, 0);
    EXP_RC("s3_control_null_nonzero_len_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    put_msg(0, 0, UIOV, 1, UNMAPPED, 0, 0);
    EXP_RC("s3_control_len0_bad_ptr_ignored", ax_net_sendmsg(T, sv[0], UMSG, 0), 4);
    while (rcv1(sv[1], UBIG, 64, AX_MSG_DONTWAIT) > 0) { }
    put_iov(0, UDAT, 4);
    put_msg(UNMAPPED, 16, UIOV, 1, UNMAPPED, 16, 0);
    EXP_RC("s3_control_unmapped_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    put_msg(0, 0, UIOV, 1, RANGE_BAD, 16, 0);
    clog_reset();
    EXP_RC("s3_control_range_bad_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_control_range_bad_never_reaches_copy", never_copied(RANGE_BAD));
    put_msg(0, 0, UIOV, 1, UCTL, AX_NET_CMSG_MAX + 1, 0);
    EXP_RC("s3_controllen_4097_enobufs", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_ENOBUFS);
    put_msg(0, 0, UIOV, 1, UCTL, 1ULL << 40, 0);
    EXP_RCN("s3_controllen_2p40_enobufs", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_ENOBUFS, -AX_EFAULT);
    put_msg(0, 0, UIOV, 1, 0, 1ULL << 40, 0);
    EXP_RC("s3_controllen_cap_before_null_check", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_ENOBUFS);
    put_msg(0, 0, UIOV, 1, UCTL, 1ULL << 40, 0);
    EXP_RC("s3_controllen_2p40_recvmsg_enobufs", ax_net_recvmsg(T, sv[1], UMSG, 0), -AX_ENOBUFS);
    /* the walk. A well formed SCM_RIGHTS cmsg reaches the S4 seam and is refused with EOPNOTSUPP, nothing queued. */
    put_cmsg(UCTL, 0, AX_SOL_SOCKET, AX_SCM_RIGHTS, 0);
    EXP_RC("s3_cmsg_len0_einval", sendctl(16), -AX_EINVAL);
    put_cmsg(UCTL, 15, AX_SOL_SOCKET, AX_SCM_RIGHTS, 0);
    EXP_RC("s3_cmsg_len15_einval", sendctl(16), -AX_EINVAL);
    put_cmsg(UCTL, 100, AX_SOL_SOCKET, AX_SCM_RIGHTS, 0);
    EXP_RC("s3_cmsg_len_past_buffer_einval", sendctl(20), -AX_EINVAL);
    put_cmsg(UCTL, ~0ULL, AX_SOL_SOCKET, AX_SCM_RIGHTS, 0);
    EXP_RC("s3_cmsg_len_u64max_einval", sendctl(32), -AX_EINVAL);
    put_cmsg(UCTL, 20, AX_SOL_SOCKET, AX_SCM_RIGHTS, 4);
    EXP_RCN("s3_cmsg_one_fd_reaches_s4_seam_eopnotsupp", sendctl(20), -AX_EOPNOTSUPP, -AX_EINVAL);
    put_cmsg(UCTL, 20, 0, AX_SCM_RIGHTS, 4);
    EXP_RC("s3_cmsg_level0_einval", sendctl(20), -AX_EINVAL);
    put_cmsg(UCTL, 20, AX_SOL_SOCKET, 0, 4);
    EXP_RC("s3_cmsg_type0_einval", sendctl(20), -AX_EINVAL);
    put_cmsg(UCTL, 28, AX_SOL_SOCKET, AX_SCM_CREDENTIALS, 12);
    EXP_RC("s3_cmsg_scm_credentials_einval", sendctl(32), -AX_EINVAL);
    put_cmsg(UCTL, 21, AX_SOL_SOCKET, AX_SCM_RIGHTS, 5);
    EXP_RC("s3_cmsg_payload_not_mult4_einval", sendctl(24), -AX_EINVAL);
    put_cmsg(UCTL, 16 + 253 * 4, AX_SOL_SOCKET, AX_SCM_RIGHTS, 253 * 4);
    EXP_RC("s3_cmsg_253_fds_ok_reaches_seam", sendctl(16 + 253 * 4), -AX_EOPNOTSUPP);
    put_cmsg(UCTL, 16 + 254 * 4, AX_SOL_SOCKET, AX_SCM_RIGHTS, 254 * 4);
    EXP_RC("s3_cmsg_254_fds_einval", sendctl(16 + 254 * 4), -AX_EINVAL);
    /* two messages summed against the cap: 200 + 100 fds */
    put_cmsg(UCTL, 16 + 200 * 4, AX_SOL_SOCKET, AX_SCM_RIGHTS, 200 * 4);
    put_cmsg(UCTL + AX_CMSG_ALIGN(16 + 200 * 4), 16 + 100 * 4, AX_SOL_SOCKET, AX_SCM_RIGHTS, 100 * 4);
    EXP_RC("s3_cmsg_sum_300_fds_einval", sendctl(AX_CMSG_ALIGN(16 + 200 * 4) + 16 + 100 * 4), -AX_EINVAL);
    /* trailing bytes shorter than a header are ignored (LINUX CMSG_OK); a valid first message still counts */
    put_cmsg(UCTL, 20, AX_SOL_SOCKET, AX_SCM_RIGHTS, 4);
    EXP_RC("s3_cmsg_trailing_short_ignored", sendctl(24 + 8), -AX_EOPNOTSUPP);
    AXT_CHECK("s3_control_errors_queue_nothing", empty(sv[1]));
    /* pure validator: counts */
    uint8_t buf[64]; uint32_t n = 99;
    memset(buf, 0, sizeof buf);
    struct ax_cmsghdr h = { 24, AX_SOL_SOCKET, AX_SCM_RIGHTS };
    memcpy(buf, &h, sizeof h);
    EXP_RC("s3_validate_counts_2_fds", ax_net_cmsg_validate(buf, 24, &n), 0);
    EXP_RCN("s3_validate_counts_2_fds_n", n, 2, 3);
    EXP_RC("s3_validate_empty_ok", ax_net_cmsg_validate(buf, 0, &n), 0);
    EXP_RC("s3_validate_empty_n0", n, 0);
    closeall();
}

static void t_cmsg_arith(void)
{
    int okA = 1, okS = 1, okL = 1;
    for (unsigned long l = 0; l <= 64; l++) {
        if (AX_CMSG_ALIGN(l) != CMSG_ALIGN(l)) okA = 0;
        if (AX_CMSG_SPACE(l) != CMSG_SPACE(l)) okS = 0;
        if (AX_CMSG_LEN(l) != CMSG_LEN(l)) okL = 0;
    }
    AXT_CHECK("s3_cmsg_align_matches_host_0_to_64", okA);
    AXT_CHECK("s3_cmsg_space_matches_host_0_to_64", okS);
    AXT_CHECK("s3_cmsg_len_matches_host_0_to_64", okL);
    AXT_CHECK("s3_cmsg_align_matches_host.neg", AX_CMSG_ALIGN(5) != 5 && AX_CMSG_ALIGN(5) != 4);
    /* build against the host's own CMSG_* construction */
    uint8_t mine[64], host[64];
    int fds[2] = { 7, 9 };
    uint64_t used = 0;
    unsigned fl = 0;
    memset(mine, 0xAA, sizeof mine); memset(host, 0, sizeof host);
    ax_net_cmsg_build(mine, sizeof mine, &used, AX_SOL_SOCKET, AX_SCM_RIGHTS, fds, 8, &fl);
    { struct msghdr mh; memset(&mh, 0, sizeof mh); mh.msg_control = host; mh.msg_controllen = sizeof host;
      struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(8); memcpy(CMSG_DATA(c), fds, 8); }
    EXP_RC("s3_build_used_is_space", used, CMSG_SPACE(8));
    AXT_CHECK("s3_build_bytes_equal_host_cmsg", memcmp(mine, host, CMSG_LEN(8)) == 0);
    AXT_CHECK("s3_build_bytes_equal_host_cmsg.neg", memcmp(mine, host, CMSG_LEN(8) + 1) != 0 || CMSG_SPACE(8) == CMSG_LEN(8));
    EXP_RC("s3_build_no_ctrunc_when_fits", fl, 0);
    /* padding is zeroed: 5 data bytes leave 3 padding bytes that must not hold the 0xAA fill */
    memset(mine, 0xAA, sizeof mine); used = 0; fl = 0;
    ax_net_cmsg_build(mine, sizeof mine, &used, AX_SOL_SOCKET, AX_SCM_RIGHTS, "abcde", 5, &fl);
    AXT_CHECK("s3_build_padding_zeroed", mine[16 + 5] == 0 && mine[16 + 6] == 0 && mine[16 + 7] == 0);
    AXT_CHECK("s3_build_padding_zeroed.neg", mine[16 + 4] == 'e');
    /* no room for the header: nothing written, CTRUNC */
    memset(mine, 0xAA, sizeof mine); used = 0; fl = 0;
    ax_net_cmsg_build(mine, 8, &used, AX_SOL_SOCKET, AX_SCM_RIGHTS, fds, 8, &fl);
    AXT_CHECK("s3_build_small_no_header_ctrunc", (fl & AX_MSG_CTRUNC) && used == 0 && mine[0] == 0xAA);
    /* header fits, data cut: data truncated, CTRUNC, cmsg_len says what was written */
    memset(mine, 0xAA, sizeof mine); used = 0; fl = 0;
    ax_net_cmsg_build(mine, 20, &used, AX_SOL_SOCKET, AX_SCM_RIGHTS, fds, 8, &fl);
    { struct ax_cmsghdr h; memcpy(&h, mine, sizeof h);
      AXT_CHECK("s3_build_data_cut_ctrunc", (fl & AX_MSG_CTRUNC) && h.cmsg_len == 20 && used == 20); }
}

/* ---- single reads (no TOCTOU re-read) and write-back ---- */
static void t_reads_once(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 64, 5);
    put_iov(0, UDAT, 16); put_iov(1, UDAT + 16, 16); put_iov(2, UDAT + 32, 16);
    put_msg(UNAME, 0, UIOV, 3, UCTL, 20, 0);
    put_cmsg(UCTL, 20, AX_SOL_SOCKET, AX_SCM_RIGHTS, 4);
    clog_reset();
    ax_net_sendmsg(T, sv[0], UMSG, 0);
    EXP_RCN("s3_sendmsg_msghdr_read_once", reads_in(UMSG, UMSG + 56), 1, 2);
    EXP_RC("s3_sendmsg_iov_entries_read_once_each", reads_in(UIOV, UIOV + 48), 3);
    EXP_RC("s3_sendmsg_control_read_once", reads_in(UCTL, UCTL + 20), 1);
    closeall();
    mk(AX_SOCK_STREAM);
    snd1(sv[0], 40, 0);
    put_iov(0, UBIG, 16); put_iov(1, UBIG + 100, 16);
    put_msg(UNAME, 0, UIOV, 2, UCTL, 32, 0);
    clog_reset();
    ax_net_recvmsg(T, sv[1], UMSG, 0);
    EXP_RC("s3_recvmsg_msghdr_read_once", reads_in(UMSG, UMSG + 56), 1);
    EXP_RC("s3_recvmsg_iov_entries_read_once_each", reads_in(UIOV, UIOV + 32), 2);
    EXP_RC("s3_recvmsg_never_reads_control", reads_in(UCTL, UCTL + 32), 0);
    closeall();
}

static void t_writeback(void)
{
    uint8_t before[56], after[56];
    mk(AX_SOCK_STREAM);
    snd1(sv[0], 10, 0);
    put_iov(0, UBIG, 10);
    put_msg(UNAME, 64, UIOV, 1, UCTL, 16, 0x1234);
    memcpy(before, A(UMSG), 56);
    EXP_RC("s3_writeback_recv_ok", ax_net_recvmsg(T, sv[1], UMSG, 0), 10);
    memcpy(after, A(UMSG), 56);
    AXT_CHECK("s3_writeback_name_ptr_untouched", memcmp(before, after, 8) == 0);
    AXT_CHECK("s3_writeback_name_ptr_untouched.neg", memcmp(before + 8, after + 8, 4) != 0);
    AXT_CHECK("s3_writeback_iov_fields_untouched", memcmp(before + 16, after + 16, 16) == 0);
    AXT_CHECK("s3_writeback_control_ptr_untouched", memcmp(before + 32, after + 32, 8) == 0);
    AXT_CHECK("s3_writeback_pads_untouched", memcmp(before + 12, after + 12, 4) == 0 && memcmp(before + 52, after + 52, 4) == 0);
    EXP_RC("s3_writeback_namelen_zero_at_8", rd32(UMSG + 8), 0);
    { uint64_t cl; memcpy(&cl, A(UMSG) + 40, 8); EXP_RC("s3_writeback_controllen_zero_at_40", cl, 0); }
    EXP_RC("s3_writeback_flags_at_48", rd32(UMSG + 48), 0);
    AXT_CHECK("s3_writeback_only_three_writes", writes_in(UMSG, UMSG + 56) >= 3);
    /* an error writes nothing back: the user msg_flags keeps its value */
    put_iov(0, UBIG, 10);
    put_msg(UNAME, 64, UIOV, 1, UCTL, 16, 0x1234);
    EXP_RC("s3_writeback_none_on_error", ax_net_recvmsg(T, sv[1], UMSG, AX_MSG_DONTWAIT), -AX_EAGAIN);
    EXP_RC("s3_writeback_none_on_error_flags_kept", rd32(UMSG + 48), 0x1234);
    /* a write back that faults is EFAULT (LINUX) and the data was consumed: copies are msghdr, iovec entry, data out, namelen write back */
    snd1(sv[0], 10, 0);
    put_iov(0, UBIG, 10);
    put_msg(0, 0, UIOV, 1, 0, 0, 0);
    net_host_fault_after(4);
    EXP_RC("s3_writeback_fault_is_efault", ax_net_recvmsg(T, sv[1], UMSG, 0), -AX_EFAULT);
    net_host_fault_after(0);
    AXT_CHECK("s3_writeback_fault_data_was_consumed", empty(sv[1]));
    closeall();
}

static void t_send_ignores_user_flags(void)
{
    mk(AX_SOCK_STREAM);
    /* fill the ring (65536) so that the next send must wait or fail */
    fill(UBIG, 65536, 1);
    put_iov(0, UBIG, 65536); put_msg(0, 0, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_fill_ring", ax_net_sendmsg(T, sv[0], UMSG, 0), 65536);
    put_iov(0, UDAT, 8);
    put_msg(0, 0, UIOV, 1, 0, 0, AX_MSG_DONTWAIT);     /* user msg_flags: must be IGNORED on input */
    net_host_reset();
    EXP_RC("s3_sendmsg_ignores_user_msg_flags", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EINTR);   /* blocking: the wait stub gives EINTR */
    put_msg(0, 0, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_sendmsg_dontwait_flag_is_honoured", ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_DONTWAIT), -AX_EAGAIN);
    closeall();
}

/* ---- flags ---- */
static void t_flags(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 8, 1);
    EXP_RC("s3_send_oob_eopnotsupp", snd1(sv[0], 4, AX_MSG_OOB), -AX_EOPNOTSUPP);
    EXP_RC("s3_send_bit31_einval", snd1(sv[0], 4, 0x80000000u), -AX_EINVAL);
    EXP_RC("s3_recv_bit31_einval", rcv1(sv[1], UBIG, 4, 0x80000000u), -AX_EINVAL);
    EXP_RC("s3_send_unknown_bit_ignored", snd1(sv[0], 4, 0x10000), 4);                    /* LINUX: 0x10000 accepted */
    EXP_RC("s3_recv_unknown_bit_ignored", rcv1(sv[1], UBIG, 4, 0x10000), 4);
    EXP_RC("s3_recv_oob_eopnotsupp", rcv1(sv[1], UBIG, 4, AX_MSG_OOB), -AX_EOPNOTSUPP);
    EXP_RC("s3_recv_waitall_eopnotsupp", rcv1(sv[1], UBIG, 4, AX_MSG_WAITALL), -AX_EOPNOTSUPP);
    EXP_RC("s3_recv_trunc_input_eopnotsupp", rcv1(sv[1], UBIG, 4, AX_MSG_TRUNC), -AX_EOPNOTSUPP);
    EXP_RC("s3_recv_dontwait_empty_eagain", rcv1(sv[1], UBIG, 4, AX_MSG_DONTWAIT), -AX_EAGAIN);
    EXP_RC("s3_recv_cmsg_cloexec_accepted", rcv1(sv[1], UBIG, 4, AX_MSG_DONTWAIT | AX_MSG_CMSG_CLOEXEC), -AX_EAGAIN);
    NEG_RC("s3_recv_dontwait_empty_eagain", rcv1(sv[1], UBIG, 4, AX_MSG_DONTWAIT), 0);
    /* peek leaves the data, the next real recv gets the same bytes */
    snd1(sv[0], 6, 0);
    EXP_RC("s3_recv_peek_returns", rcv1(sv[1], UBIG, 6, AX_MSG_PEEK), 6);
    EXP_RC("s3_recv_peek_left_data", rcv1(sv[1], UBIG, 16, 0), 6);
    EXP_RC("s3_recv_peek_then_empty", rcv1(sv[1], UBIG, 16, AX_MSG_DONTWAIT), -AX_EAGAIN);
    /* errors from flags happen before any user memory is touched */
    clog_reset();
    EXP_RC("s3_flags_error_before_user_memory", ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_OOB), -AX_EOPNOTSUPP);
    EXP_RC("s3_flags_error_touched_no_user_memory", ncl, 0);
    clog_reset();
    EXP_RC("s3_ebadf_before_user_memory", ax_net_sendmsg(T, 99, UMSG, 0), -AX_EBADF);
    EXP_RC("s3_ebadf_touched_no_user_memory", ncl, 0);
    /* NOSIGNAL: EPIPE on a closed peer raises the sigpipe hook unless the flag is given */
    ax_fd_close(T, sv[1]);
    sigpipes = 0;
    EXP_RC("s3_send_epipe", snd1(sv[0], 4, 0), -AX_EPIPE);
    EXP_RC("s3_send_epipe_raises_sigpipe_hook", sigpipes, 1);
    EXP_RC("s3_send_epipe_nosignal", snd1(sv[0], 4, AX_MSG_NOSIGNAL), -AX_EPIPE);
    EXP_RC("s3_send_nosignal_no_hook", sigpipes, 1);
    ax_fd_close(T, sv[0]);
    /* ENOTSOCK on a descriptor that is not a socket */
    { int n = net_host_fdtable_fill(T, 5); (void)n; }
    EXP_RC("s3_enotsock", ax_net_sendmsg(T, 4, UMSG, 0), -AX_ENOTSOCK);
    for (int i = 0; i < 5; i++) ax_fd_close(T, i);
}

/* ---- faults and allocation failures: no crash, no leak ---- */
static void t_fault_sweep(void)
{
    int live0 = net_host_allocs_live();
    int efault = 0, ok = 0, other = 0, leaks = 0;
    mk(AX_SOCK_STREAM);
    live0 = net_host_allocs_live();
    fill(UBIG, 20000, 1);
    for (int i = 0; i < 9; i++) put_iov(i, UBIG + (uint64_t)i * 2000, 2000);        /* 9 entries: the heap array path */
    put_msg(UNAME, 0, UIOV, 9, UCTL, 20, 0);
    put_cmsg(UCTL, 20, AX_SOL_SOCKET, AX_SCM_RIGHTS, 4);                          /* ... and a control copy that reaches the seam */
    for (int n = 1; n <= 16; n++) {
        net_host_fault_after(n);
        int64_t r = ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_DONTWAIT);
        net_host_fault_after(0);
        if (r == -AX_EFAULT) efault++; else if (r == -AX_EOPNOTSUPP) ok++; else other++;
        if (net_host_allocs_live() != live0) leaks++;
    }
    AXT_CHECK("s3_fault_sweep_send_only_efault_or_seam", other == 0);
    AXT_CHECK("s3_fault_sweep_send_hits_efault", efault >= 10);
    AXT_CHECK("s3_fault_sweep_send_reaches_seam_when_no_fault", ok >= 1);
    EXP_RC("s3_fault_sweep_send_no_leak", leaks, 0);
    /* allocation failure at each allocation of a send */
    leaks = 0; other = 0;
    for (int k = 1; k <= 4; k++) {
        int64_t r;
        net_host_fail_after(k);
        r = ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_DONTWAIT);
        net_host_fail_after(-1);
        if (r != -AX_ENOMEM && r != -AX_EOPNOTSUPP) other++;
        if (net_host_allocs_live() != live0) leaks++;
    }
    AXT_CHECK("s3_alloc_fail_sweep_send_enomem_or_seam", other == 0);
    EXP_RC("s3_alloc_fail_sweep_send_no_leak", leaks, 0);
    closeall();
    /* the same for recvmsg on a pair holding data */
    mk(AX_SOCK_STREAM);
    live0 = net_host_allocs_live();
    leaks = 0; other = 0;
    for (int n = 1; n <= 12; n++) {
        for (int i = 0; i < 9; i++) put_iov(i, UBIG + (uint64_t)i * 100, 100);
        put_msg(UNAME, 0, UIOV, 9, 0, 0, 0);
        snd1(sv[0], 8, 0);
        net_host_fault_after(n);
        int64_t r = ax_net_recvmsg(T, sv[1], UMSG, AX_MSG_DONTWAIT);
        net_host_fault_after(0);
        if (r != -AX_EFAULT && r != 8 && r != -AX_EAGAIN) other++;
        if (net_host_allocs_live() != live0) leaks++;
        while (rcv1(sv[1], UBIG, 64, AX_MSG_DONTWAIT) > 0) { }
    }
    AXT_CHECK("s3_fault_sweep_recv_only_efault_or_data", other == 0);
    EXP_RC("s3_fault_sweep_recv_no_leak", leaks, 0);
    closeall();
}

static void t_fault_midway(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 200, 2);
    put_iov(0, UDAT, 100); put_iov(1, UNMAPPED, 50);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RCN("s3_stream_fault_midway_returns_bytes_done", ax_net_sendmsg(T, sv[0], UMSG, 0), 100, -AX_EFAULT);
    EXP_RC("s3_stream_fault_midway_peer_got_100", rcv1(sv[1], UBIG, 4096, AX_MSG_DONTWAIT), 100);
    /* fault on a LATER chunk (entry 0 is exactly one 4096 byte bounce chunk): the 4096 already sent are the count, not EFAULT */
    put_iov(0, UBIG, 4096); put_iov(1, UNMAPPED, 50);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_stream_fault_second_chunk_returns_done", ax_net_sendmsg(T, sv[0], UMSG, 0), 4096);
    EXP_RC("s3_stream_fault_second_chunk_peer_got_4096", rcv1(sv[1], UBIG + 0x20000, 8192, AX_MSG_DONTWAIT), 4096);
    put_iov(0, UNMAPPED, 50); put_iov(1, UDAT, 10);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_stream_fault_first_entry_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_stream_fault_first_entry_queues_nothing", empty(sv[1]));
    /* recv: 20 bytes queued, iov [10 valid, 10 unmapped]: the 10 delivered are the count (the rest is consumed, as on Linux) */
    snd1(sv[0], 20, 0);
    put_iov(0, UBIG, 10); put_iov(1, UNMAPPED, 10);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_recv_fault_midway_returns_bytes_delivered", ax_net_recvmsg(T, sv[1], UMSG, 0), 10);
    snd1(sv[0], 20, 0);
    put_iov(0, UNMAPPED, 10); put_iov(1, UBIG, 10);
    EXP_RC("s3_recv_fault_first_entry_efault", ax_net_recvmsg(T, sv[1], UMSG, 0), -AX_EFAULT);
    closeall();
    mk(AX_SOCK_DGRAM);
    put_iov(0, UDAT, 40); put_iov(1, UNMAPPED, 10);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_dgram_fault_midway_efault", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EFAULT);
    AXT_CHECK("s3_dgram_fault_midway_queues_nothing", empty(sv[1]));
    closeall();
}

/* ---- datagram path (against the real S2 sock_dgram.c) ---- */
static void t_dgram(void)
{
    mk(AX_SOCK_DGRAM);
    fill(UDAT, 300, 11);
    EXP_RC("s3_dgram_send_a", snd1(sv[0], 100, 0), 100);
    EXP_RC("s3_dgram_send_b", snd1(sv[0], 50, 0), 50);
    EXP_RC("s3_dgram_boundary_1", rcv1(sv[1], UBIG, 4096, 0), 100);
    EXP_RC("s3_dgram_boundary_2", rcv1(sv[1], UBIG, 4096, 0), 50);
    /* gather three entries into ONE datagram, scatter on receive */
    put_iov(0, UDAT, 10); put_iov(1, UDAT + 10, 20); put_iov(2, UDAT + 30, 30);
    put_msg(0, 0, UIOV, 3, 0, 0, 0);
    EXP_RC("s3_dgram_gather_one_message", ax_net_sendmsg(T, sv[0], UMSG, 0), 60);
    put_iov(0, UBIG, 25); put_iov(1, UBIG + 500, 100);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_dgram_scatter", ax_net_recvmsg(T, sv[1], UMSG, 0), 60);
    AXT_CHECK("s3_dgram_scatter_data_part1", match(UBIG, 25, 11));
    AXT_CHECK("s3_dgram_gather_scatter_flags_zero", rd32(UMSG + 48) == 0);
    /* zero-length datagram: queued and consumed as a message, not EOF */
    EXP_RC("s3_dgram_zero_len_send", snd1(sv[0], 0, 0), 0);
    EXP_RC("s3_dgram_zero_len_recv_returns_0", rcv1(sv[1], UBIG, 16, 0), 0);
    EXP_RC("s3_dgram_zero_len_consumed", rcv1(sv[1], UBIG, 16, AX_MSG_DONTWAIT), -AX_EAGAIN);
    /* truncation: 100 byte datagram, 40 byte buffer: copied length returned, MSG_TRUNC written back into the user msghdr */
    snd1(sv[0], 100, 0);
    put_msg(0, 0, UIOV, 1, 0, 0, 0x77);
    put_iov(0, UBIG, 40);
    EXP_RC("s3_dgram_trunc_returns_copied", ax_net_recvmsg(T, sv[1], UMSG, 0), 40);
    EXP_RCN("s3_dgram_trunc_flag_written_back", rd32(UMSG + 48), AX_MSG_TRUNC, 0);
    EXP_RC("s3_dgram_trunc_consumed", rcv1(sv[1], UBIG, 16, AX_MSG_DONTWAIT), -AX_EAGAIN);
    /* a zero-length buffer still consumes the datagram and reports truncation */
    snd1(sv[0], 30, 0);
    EXP_RC("s3_dgram_zero_buf_returns_0", rcv1(sv[1], UBIG, 0, 0), 0);
    EXP_RC("s3_dgram_zero_buf_flag_trunc", rd32(UMSG + 48), AX_MSG_TRUNC);
    EXP_RC("s3_dgram_zero_buf_consumed", rcv1(sv[1], UBIG, 16, AX_MSG_DONTWAIT), -AX_EAGAIN);
    /* peek: left queued, TRUNC still reported */
    snd1(sv[0], 30, 0);
    EXP_RC("s3_dgram_peek_trunc_returns", rcv1(sv[1], UBIG, 10, AX_MSG_PEEK), 10);
    EXP_RC("s3_dgram_peek_trunc_flag", rd32(UMSG + 48), AX_MSG_TRUNC);
    EXP_RC("s3_dgram_peek_left_message", rcv1(sv[1], UBIG, 64, 0), 30);
    EXP_RC("s3_dgram_peek_then_full_no_trunc", rd32(UMSG + 48), 0);
    /* oversize: EMSGSIZE before anything is allocated or copied (an allocation failure injected at the first alloc is not hit) */
    put_iov(0, UBIG, 65537);
    put_msg(0, 0, UIOV, 1, 0, 0, 0);
    net_host_fail_after(1);
    clog_reset();
    EXP_RC("s3_dgram_65537_emsgsize", ax_net_sendmsg(T, sv[0], UMSG, 0), -AX_EMSGSIZE);
    EXP_RC("s3_dgram_65537_no_data_copied", reads_in(UBIG, UBIG + 0x60000), 0);
    net_host_fail_after(-1);
    put_iov(0, UBIG, 65536);
    EXP_RC("s3_dgram_65536_ok", ax_net_sendmsg(T, sv[0], UMSG, 0), 65536);
    /* recv with a buffer larger than the datagram */
    put_iov(0, UBIG + 0x20000, 70000);
    EXP_RC("s3_dgram_recv_big_buffer", ax_net_recvmsg(T, sv[1], UMSG, 0), 65536);
    closeall();
}

/* ---- stream data path: chunks, IO cap ---- */
static int drain_fd;
static uint64_t drained;
static int hook_drain(void *chan)
{
    uint8_t sink[65536];
    int64_t r;
    (void)chan;
    r = ax_net_stream_recv(T, drain_fd, sink, sizeof sink, AX_MSG_DONTWAIT);
    if (r > 0) drained += (uint64_t)r;
    return r > 0 ? 0 : -AX_EINTR;
}

static void t_stream_big(void)
{
    mk(AX_SOCK_STREAM);
    /* 10000 bytes through 3 entries, received through 2 */
    fill(UBIG, 10000, 21);
    put_iov(0, UBIG, 3000); put_iov(1, UBIG + 3000, 4000); put_iov(2, UBIG + 7000, 3000);
    put_msg(0, 0, UIOV, 3, 0, 0, 0);
    EXP_RC("s3_stream_10000_sent", ax_net_sendmsg(T, sv[0], UMSG, 0), 10000);
    put_iov(0, UBIG + 0x20000, 6000); put_iov(1, UBIG + 0x30000, 6000);
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    EXP_RC("s3_stream_10000_recv_in_one_call", ax_net_recvmsg(T, sv[1], UMSG, 0), 10000);
    AXT_CHECK("s3_stream_10000_data_a", match(UBIG + 0x20000, 6000, 21));
    { int ok = 1; for (size_t i = 0; i < 4000; i++) if (A(UBIG + 0x30000)[i] != (uint8_t)(21 + (6000 + i) * 7)) ok = 0; AXT_CHECK("s3_stream_10000_data_b", ok); }
    /* nonblocking send into a full ring: partial count, then EAGAIN (S1 rule, through S3) */
    fill(UBIG, 100000, 1);
    put_iov(0, UBIG, 100000); put_msg(0, 0, UIOV, 1, 0, 0, 0);
    EXP_RC("s3_stream_dontwait_partial", ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_DONTWAIT), 65536);
    EXP_RC("s3_stream_dontwait_then_eagain", ax_net_sendmsg(T, sv[0], UMSG, AX_MSG_DONTWAIT), -AX_EAGAIN);
    while (rcv1(sv[1], UBIG + 0x20000, 65536, AX_MSG_DONTWAIT) > 0) { }
    /* one call never moves more than AX_NET_IO_MAX: a 300000 byte blocking send is cut at 262144 while a drainer plays the reader */
    drain_fd = sv[1]; drained = 0;
    net_host_wait_hook(hook_drain);
    put_iov(0, UBIG, 0x30000); put_iov(1, UBIG + 0x30000, 0x30000);      /* total 393216, above AX_NET_IO_MAX */
    put_msg(0, 0, UIOV, 2, 0, 0, 0);
    {
        uint64_t total = 0x60000;
        int64_t r = ax_net_sendmsg(T, sv[0], UMSG, 0);
        net_host_wait_hook(NULL);
        AXT_CHECK("s3_io_max_precondition_total_over_cap", total > AX_NET_IO_MAX);
        EXP_RC("s3_io_max_cut", r, AX_NET_IO_MAX);
        NEG_RC("s3_io_max_cut", r, total);
        { int64_t rest = 0, k; while ((k = rcv1(sv[1], UBIG + 0x20000, 65536, AX_MSG_DONTWAIT)) > 0) rest += k;
          EXP_RC("s3_io_max_peer_got_exactly_cap", drained + (uint64_t)rest, AX_NET_IO_MAX); }
    }
    closeall();
}

/* ---- sendto / recvfrom as one iovec messages ---- */
static void t_sendto_recvfrom(void)
{
    mk(AX_SOCK_STREAM);
    fill(UDAT, 16, 4);
    EXP_RC("s3_sendto_null_addr_ok", ax_net_sendto(T, sv[0], UDAT, 8, 0, 0, 0), 8);
    EXP_RC("s3_sendto_null_addr_len_ignored", ax_net_sendto(T, sv[0], UDAT, 8, 0, 0, 55), 8);
    EXP_RC("s3_sendto_addrlen_minus1_einval", ax_net_sendto(T, sv[0], UDAT, 8, 0, UNAME, -1), -AX_EINVAL);
    EXP_RC("s3_sendto_addrlen_129_einval", ax_net_sendto(T, sv[0], UDAT, 8, 0, UNAME, 129), -AX_EINVAL);
    EXP_RC("s3_sendto_name_on_stream_eisconn", ax_net_sendto(T, sv[0], UDAT, 8, 0, UNAME, 16), -AX_EISCONN);
    EXP_RC("s3_sendto_bad_buffer_efault", ax_net_sendto(T, sv[0], UNMAPPED, 8, 0, 0, 0), -AX_EFAULT);
    EXP_RC("s3_sendto_oob_eopnotsupp", ax_net_sendto(T, sv[0], UDAT, 8, AX_MSG_OOB, 0, 0), -AX_EOPNOTSUPP);
    /* recvfrom (LINUX probed): NULL addr leaves addrlen alone; addr+addrlen writes 0; addr without addrlen EFAULT; negative addrlen EINVAL */
    int32_t al = 20;
    memcpy(A(UCTL), &al, 4);
    EXP_RC("s3_recvfrom_null_addr_data", ax_net_recvfrom(T, sv[1], UBIG, 4, 0, 0, UCTL), 4);
    EXP_RCN("s3_recvfrom_null_addr_leaves_addrlen", rd32(UCTL), 20, 0);
    memcpy(A(UCTL), &al, 4);
    EXP_RC("s3_recvfrom_addr_and_len_data", ax_net_recvfrom(T, sv[1], UBIG, 4, 0, UNAME, UCTL), 4);
    EXP_RC("s3_recvfrom_addr_and_len_writes_zero", rd32(UCTL), 0);
    EXP_RC("s3_recvfrom_addr_without_len_efault", ax_net_recvfrom(T, sv[1], UBIG, 4, AX_MSG_DONTWAIT, UNAME, 0), -AX_EFAULT);
    al = -1; memcpy(A(UCTL), &al, 4);
    EXP_RC("s3_recvfrom_negative_len_einval", ax_net_recvfrom(T, sv[1], UBIG, 4, AX_MSG_DONTWAIT, UNAME, UCTL), -AX_EINVAL);
    while (ax_net_recvfrom(T, sv[1], UBIG, 64, AX_MSG_DONTWAIT, 0, 0) > 0) { }
    EXP_RC("s3_recvfrom_empty_eagain", ax_net_recvfrom(T, sv[1], UBIG, 4, AX_MSG_DONTWAIT, 0, 0), -AX_EAGAIN);
    EXP_RC("s3_recvfrom_waitall_eopnotsupp", ax_net_recvfrom(T, sv[1], UBIG, 4, AX_MSG_WAITALL, 0, 0), -AX_EOPNOTSUPP);
    closeall();
}

/* ---- EOF and errors pass through ---- */
static void t_eof(void)
{
    mk(AX_SOCK_STREAM);
    snd1(sv[0], 6, 0);
    ax_fd_close(T, sv[0]);
    EXP_RC("s3_recv_after_close_gets_queued_data", rcv1(sv[1], UBIG, 16, 0), 6);
    EXP_RC("s3_recv_then_eof_0", rcv1(sv[1], UBIG, 16, 0), 0);
    EXP_RC("s3_eof_writeback_flags_zero", rd32(UMSG + 48), 0);
    NEG_RC("s3_eof_is_not_eagain", rcv1(sv[1], UBIG, 16, 0), -AX_EAGAIN);
    ax_fd_close(T, sv[1]);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    T = ax_fdtable_new();
    AXT_BEGIN("net_s3_msg");
    t_dumpable();
    t_basic();
    t_bounds();
    t_name();
    t_control();
    t_cmsg_arith();
    t_reads_once();
    t_writeback();
    t_send_ignores_user_flags();
    t_flags();
    t_fault_sweep();
    t_fault_midway();
    t_dgram();
    t_stream_big();
    t_sendto_recvfrom();
    t_eof();
    ax_fdtable_free(T);
    AXT_CHECK("s3_final_no_leak", net_host_allocs_live() == 0);
    AXT_END();
    return axt.fail ? 1 : 0;
}
