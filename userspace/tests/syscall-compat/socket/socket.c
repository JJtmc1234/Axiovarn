/* SPDX-License-Identifier: MIT */
/* T033 / T014 syscall-compat: socketpair + AF_UNIX stream/dgram/seqpacket + SCM_RIGHTS (L10-W02).
 * One group, one static executable. FIRST HOST PROBES: written against host Linux (HOST-ORACLE),
 * nothing here has run on Axiovarn. Expected values are what the host kernel returned when probed,
 * see docs/SOCKET-COMPAT-TESTS.md for the case list and the tags.
 *
 * Rules kept: no libc, raw syscalls only; no core-dumping signals (SIGPIPE is ignored AND sends use
 * MSG_NOSIGNAL); no /tmp (scratch files only inside axt_dir); every wait is bounded (MSG_DONTWAIT,
 * SOCK_NONBLOCK or poll with a timeout), so no test can block on an empty socket.
 *
 * The socket syscalls are not in kernel/include/ax/syscall.h yet, so this file carries local AXS_*
 * names with the Linux x86-64 numbers. Replace them with AX_SYS_* / AX_* once the ABI headers have them. */
#include "axt.h"
#include "axt_linux.h"

/* ---- local ABI (Linux x86-64 values; to move into <ax/...> when the socket ABI lands) ---- */
#define AXS_NR_socket      41
#define AXS_NR_sendto      44
#define AXS_NR_recvfrom    45
#define AXS_NR_sendmsg     46
#define AXS_NR_recvmsg     47
#define AXS_NR_shutdown    48
#define AXS_NR_bind        49
#define AXS_NR_listen      50
#define AXS_NR_accept      43
#define AXS_NR_connect     42
#define AXS_NR_getsockname 51
#define AXS_NR_getpeername 52
#define AXS_NR_socketpair  53
#define AXS_NR_getsockopt  55

#define AXS_AF_UNSPEC 0
#define AXS_AF_UNIX   1
#define AXS_AF_INET   2
#define AXS_SOCK_STREAM    1
#define AXS_SOCK_DGRAM     2
#define AXS_SOCK_RAW       3
#define AXS_SOCK_SEQPACKET 5
#define AXS_SOCK_NONBLOCK 04000
#define AXS_SOCK_CLOEXEC  02000000
#define AXS_SOL_SOCKET 1
#define AXS_SO_TYPE     3
#define AXS_SO_ERROR    4
#define AXS_SO_SNDBUF   7
#define AXS_SO_RCVBUF   8
#define AXS_SO_PEERCRED 17
#define AXS_SO_ACCEPTCONN 30
#define AXS_SO_PROTOCOL 38
#define AXS_SO_DOMAIN   39
#define AXS_SCM_RIGHTS  1
#define AXS_MSG_PEEK     0x2
#define AXS_MSG_CTRUNC   0x8
#define AXS_MSG_TRUNC    0x20
#define AXS_MSG_DONTWAIT 0x40
#define AXS_MSG_NOSIGNAL 0x4000
#define AXS_MSG_CMSG_CLOEXEC 0x40000000
#define AXS_SHUT_RD 0
#define AXS_SHUT_WR 1
#define AXS_SHUT_RDWR 2
#define AXS_EISCONN 106
#define AXS_ECONNREFUSED 111
#define AXS_ENOBUFS 105
#define AXS_UIO_MAXIOV 1024
#define AX_ESPIPE_FALLBACK 29
#define AXS_SCM_MAX_FD 253

struct axs_msghdr {
    void *msg_name; unsigned int msg_namelen; unsigned int _pad0;
    struct ax_iovec *msg_iov; unsigned long msg_iovlen;
    void *msg_control; unsigned long msg_controllen;
    int msg_flags; int _pad1;
};
struct axs_cmsghdr { unsigned long cmsg_len; int cmsg_level; int cmsg_type; };
struct axs_ucred { int pid; unsigned int uid; unsigned int gid; };
struct axs_pollfd { int fd; short events; short revents; };
struct axs_sigaction { unsigned long handler; unsigned long flags; unsigned long restorer; unsigned long mask; };

#define CMSG_ALIGN8(n) (((n) + 7UL) & ~7UL)
#define CMSG_LEN_(n)   (sizeof(struct axs_cmsghdr) + (n))
#define CMSG_SPACE_(n) (sizeof(struct axs_cmsghdr) + CMSG_ALIGN8(n))
#define CMSG_DATA_(c)  ((unsigned char *)((struct axs_cmsghdr *)(c) + 1))

/* ---- thin wrappers ---- */
static long sp(long type, long flags, int fd[2]) { return axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, type | flags, 0, (long)fd); }
static long sys_close(long fd) { return axt_syscall1(AX_SYS_close, fd); }
static long sys_read(long fd, void *b, long n) { return axt_syscall3(AX_SYS_read, fd, (long)b, n); }
static long sys_write(long fd, const void *b, long n) { return axt_syscall3(AX_SYS_write, fd, (long)b, n); }
static long snd(long fd, const void *b, long n, long fl) { return axt_syscall6(AXS_NR_sendto, fd, (long)b, n, fl | AXS_MSG_NOSIGNAL, 0, 0); }
static long rcv(long fd, void *b, long n, long fl) { return axt_syscall6(AXS_NR_recvfrom, fd, (long)b, n, fl | AXS_MSG_DONTWAIT, 0, 0); }
static long sendmsg_(long fd, struct axs_msghdr *m, long fl) { return axt_syscall3(AXS_NR_sendmsg, fd, (long)m, fl | AXS_MSG_NOSIGNAL); }
static long recvmsg_(long fd, struct axs_msghdr *m, long fl) { return axt_syscall3(AXS_NR_recvmsg, fd, (long)m, fl | AXS_MSG_DONTWAIT); }
static long fcntl_(long fd, long cmd, long arg) { return axt_syscall3(AX_SYS_fcntl, fd, cmd, arg); }
static long getsockopt_(long fd, long lvl, long opt, void *v, int *len) { return axt_syscall5(AXS_NR_getsockopt, fd, lvl, opt, (long)v, (long)len); }
static void close2(int fd[2]) { sys_close(fd[0]); sys_close(fd[1]); }

/* poll with a bounded timeout (ms). Returns revents of fd, or -errno. */
static long poll1(int fd, short ev, int ms) {
    struct axs_pollfd p = { fd, ev, 0 };
    long r = axt_syscall3(AX_SYS_poll, (long)&p, 1, ms);
    if (r < 0) return r;
    return p.revents;
}
static long lowest_free(void) { long f = axt_syscall1(AX_SYS_dup, 1); if (f >= 0) sys_close(f); return f; }
static void ignore_sigpipe(void) {
    struct axs_sigaction sa = { AX_SIG_IGN, 0, 0, 0 };
    axt_syscall4(AX_SYS_rt_sigaction, AX_SIGPIPE, (long)&sa, 0, 8);
}
static long pipe_(int fd[2]) { return axt_syscall2(AX_SYS_pipe2, (long)fd, 0); }

/* One-iovec send of buf with an optional SCM_RIGHTS cmsg carrying nfds fds. */
static long send_fds(int s, const void *buf, long n, const int *fds, int nfds, long fl) {
    struct ax_iovec iov = { (void *)buf, (unsigned long)n };
    unsigned char cbuf[CMSG_SPACE_(4 * 260)] __attribute__((aligned(8)));
    struct axs_msghdr m = { 0 };
    m.msg_iov = &iov; m.msg_iovlen = n >= 0 ? 1 : 0;
    if (nfds > 0) {
        struct axs_cmsghdr *c = (struct axs_cmsghdr *)cbuf;
        memset(cbuf, 0, sizeof cbuf);
        c->cmsg_level = AXS_SOL_SOCKET; c->cmsg_type = AXS_SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN_(4UL * nfds);
        memcpy(CMSG_DATA_(c), fds, 4UL * nfds);
        m.msg_control = cbuf; m.msg_controllen = CMSG_SPACE_(4UL * nfds);
    }
    return sendmsg_(s, &m, fl);
}
/* Receive up to n bytes plus up to maxfds fds. *got = number of fds received (counted from cmsg_len).
 * *mflags = msg_flags. Control buffer is exactly CMSG_SPACE(4*maxfds) unless ctl_override >= 0. */
static long recv_fds(int s, void *buf, long n, int *fds, int maxfds, int *got, int *mflags, long fl, long ctl_override) {
    struct ax_iovec iov = { buf, (unsigned long)n };
    unsigned char cbuf[CMSG_SPACE_(4 * 260)] __attribute__((aligned(8)));
    struct axs_msghdr m = { 0 };
    memset(cbuf, 0, sizeof cbuf);
    m.msg_iov = &iov; m.msg_iovlen = 1;
    m.msg_control = cbuf;
    m.msg_controllen = ctl_override >= 0 ? (unsigned long)ctl_override : CMSG_SPACE_(4UL * maxfds);
    m.msg_flags = 0x5a5a;   /* must be overwritten by the kernel */
    long r = recvmsg_(s, &m, fl);
    *got = 0; if (mflags) *mflags = m.msg_flags;
    if (r < 0) return r;
    for (struct axs_cmsghdr *c = (struct axs_cmsghdr *)cbuf;
         m.msg_controllen >= sizeof *c && c->cmsg_len >= sizeof *c && (unsigned char *)c + c->cmsg_len <= cbuf + m.msg_controllen && (unsigned char *)c < cbuf + sizeof cbuf;) {
        if (c->cmsg_level == AXS_SOL_SOCKET && c->cmsg_type == AXS_SCM_RIGHTS) {
            int k = (int)((c->cmsg_len - sizeof *c) / 4);
            for (int i = 0; i < k && *got < maxfds; i++) memcpy(&fds[(*got)++], CMSG_DATA_(c) + 4 * i, 4);
        }
        unsigned long adv = CMSG_ALIGN8(c->cmsg_len);
        c = (struct axs_cmsghdr *)((unsigned char *)c + adv);
        if ((unsigned char *)c + sizeof *c > cbuf + m.msg_controllen) break;
    }
    return r;
}

static char big[4 << 20];   /* 4 MiB scratch (bss) */

/* ================= creation: socketpair ================= */
// AXT-TEST: aa_process_not_dumpable
// AXT-COVERS: none
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(aa_process_not_dumpable) {   /* first test: no core file / no coredump notification can come from this process */
    ignore_sigpipe();   /* process-wide for the whole group: a plain write() to a socket whose peer is gone gives EPIPE and cannot kill the runner */
    AXT_EXPECT_EQ(axt_syscall5(157 /* prctl */, 4 /* PR_SET_DUMPABLE */, 0, 0, 0, 0), 0);
    AXT_EXPECT_EQ(axt_syscall5(157, 3 /* PR_GET_DUMPABLE */, 0, 0, 0, 0), 0);
}
// AXT-TEST: sp_stream_basic
// AXT-COVERS: close,read,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_stream_basic) {
    int s[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_TRUE(s[0] >= 3 && s[1] >= 3 && s[0] != s[1]);
    AXT_EXPECT_EQ(sys_write(s[0], "ab", 2), 2);
    AXT_EXPECT_EQ(sys_read(s[1], b, 8), 2);
    AXT_EXPECT_EQ(b[0] == 'a' && b[1] == 'b', 1);
    AXT_EXPECT_EQ(sys_write(s[1], "z", 1), 1);   /* full duplex */
    AXT_EXPECT_EQ(sys_read(s[0], b, 8), 1);
    close2(s);
}
// AXT-TEST: sp_dgram_basic
// AXT-COVERS: close,recvfrom,sendto,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_dgram_basic) {
    int s[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "hey", 3, 0), 3);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 3);
    AXT_EXPECT_EQ(snd(s[1], "yo", 2, 0), 2);
    AXT_EXPECT_EQ(rcv(s[0], b, 8, 0), 2);
    close2(s);
}
// AXT-TEST: sp_seqpacket_basic
// AXT-COVERS: close,recvfrom,sendto,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_seqpacket_basic) {   /* SEQPACKET works on host Linux; stage 1 may cut it (proposal in the doc) */
    int s[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_SEQPACKET, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "aaa", 3, 0), 3);
    AXT_EXPECT_EQ(snd(s[0], "bb", 2, 0), 2);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 3);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 2);
    sys_close(s[1]);
    AXT_EXPECT_EQ(rcv(s[0], b, 8, 0), 0);   /* EOF after peer close, like stream */
    sys_close(s[0]);
}
// AXT-TEST: sp_flag_nonblock
// AXT-COVERS: close,fcntl,read,socketpair
// AXT-ERRNO: read=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_flag_nonblock) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, AXS_SOCK_NONBLOCK, s), 0);
    AXT_EXPECT_TRUE((fcntl_(s[0], AX_F_GETFL, 0) & AX_O_NONBLOCK) != 0);
    AXT_EXPECT_TRUE((fcntl_(s[1], AX_F_GETFL, 0) & AX_O_NONBLOCK) != 0);
    AXT_EXPECT_ERRNO(sys_read(s[0], b, 4), -AX_EAGAIN);   /* plain read(), no MSG_DONTWAIT */
    close2(s);
}
// AXT-TEST: sp_flag_cloexec
// AXT-COVERS: close,fcntl,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_flag_cloexec) {
    int s[2], t[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, AXS_SOCK_CLOEXEC, s), 0);
    AXT_EXPECT_EQ(fcntl_(s[0], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_EQ(fcntl_(s[1], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_EQ(fcntl_(s[0], AX_F_GETFL, 0) & AX_O_NONBLOCK, 0);
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, t), 0);
    AXT_EXPECT_EQ(fcntl_(t[0], AX_F_GETFD, 0), 0);        /* default: not close-on-exec */
    close2(s); close2(t);
}
// AXT-TEST: sp_flag_both
// AXT-COVERS: close,fcntl,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_flag_both) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, AXS_SOCK_NONBLOCK | AXS_SOCK_CLOEXEC, s), 0);
    AXT_EXPECT_EQ(fcntl_(s[1], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    AXT_EXPECT_TRUE((fcntl_(s[1], AX_F_GETFL, 0) & AX_O_NONBLOCK) != 0);
    close2(s);
}
// AXT-TEST: sp_err_family
// AXT-COVERS: close,dup,socketpair
// AXT-ERRNO: socketpair=EAFNOSUPPORT,EOPNOTSUPP
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_err_family) {
    int s[2] = { -7, -7 }; long fd0 = lowest_free();
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_INET, AXS_SOCK_STREAM, 0, (long)s), -AX_EOPNOTSUPP);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNSPEC, AXS_SOCK_STREAM, 0, (long)s), -AX_EAFNOSUPPORT);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, 9999, AXS_SOCK_STREAM, 0, (long)s), -AX_EAFNOSUPPORT);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, -1, AXS_SOCK_STREAM, 0, (long)s), -AX_EAFNOSUPPORT);
    AXT_EXPECT_EQ(lowest_free(), fd0);   /* host WRITES the would-be fds [3,4] into sv even on failure (contents undefined, do not rely on them), but leaks no fd */
}
// AXT-TEST: sp_err_type
// AXT-COVERS: close,dup,socketpair
// AXT-ERRNO: socketpair=EINVAL,ESOCKTNOSUPPORT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_err_type) {
    int s[2] = { -7, -7 }; long fd0 = lowest_free();
    AXT_EXPECT_ERRNO(sp(4 /* SOCK_RDM */, 0, s), -AX_ESOCKTNOSUPPORT);
    AXT_EXPECT_ERRNO(sp(6 /* SOCK_DCCP */, 0, s), -AX_ESOCKTNOSUPPORT);
    AXT_EXPECT_ERRNO(sp(0, 0, s), -AX_ESOCKTNOSUPPORT);   /* type 0 */
    AXT_EXPECT_ERRNO(sp(99, 0, s), -AX_EINVAL);   /* 99 = SOCK_RAW|0x60: unknown flag bits */
    AXT_EXPECT_ERRNO(sp(AXS_SOCK_STREAM, 0x10000000, s), -AX_EINVAL);   /* unknown high flag bit */
    AXT_EXPECT_EQ(lowest_free(), fd0);
}
// AXT-TEST: sp_type_raw_is_dgram_on_host
// AXT-COVERS: close,getsockopt,recvfrom,sendto,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_type_raw_is_dgram_on_host) {   /* host quirk: AF_UNIX SOCK_RAW is accepted and behaves as SOCK_DGRAM. Propose: Axiovarn returns ESOCKTNOSUPPORT. */
    int s[2], v = -1, l = 4; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_RAW, 0, s), 0);
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, &l), 0);
    AXT_EXPECT_EQ(v, AXS_SOCK_DGRAM);
    AXT_EXPECT_EQ(snd(s[0], "aaa", 3, 0), 3);
    AXT_EXPECT_EQ(snd(s[0], "bb", 2, 0), 2);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 3);
    close2(s);
}
// AXT-TEST: sp_err_protocol
// AXT-COVERS: close,dup,socketpair
// AXT-ERRNO: socketpair=EPROTONOSUPPORT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_err_protocol) {
    int s[2] = { -7, -7 }; long fd0 = lowest_free();
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_STREAM, 2, (long)s), -AX_EPROTONOSUPPORT);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_DGRAM, 6, (long)s), -AX_EPROTONOSUPPORT);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_STREAM, -1, (long)s), -AX_EPROTONOSUPPORT);
    AXT_EXPECT_EQ(lowest_free(), fd0);
    /* protocol 1 (PF_UNIX) is accepted like 0 on the host */
    AXT_EXPECT_EQ(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_STREAM, 1, (long)s), 0);
    close2(s);
}
// AXT-TEST: sp_err_efault
// AXT-COVERS: close,dup,socketpair
// AXT-ERRNO: socketpair=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_err_efault) {
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_STREAM, 0, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(axt_syscall4(AXS_NR_socketpair, AXS_AF_UNIX, AXS_SOCK_STREAM, 0, 1), -AX_EFAULT);
    /* no fd leaked by a failed copyout: the next fd allocated is the lowest free one */
    long a = axt_syscall1(AX_SYS_dup, 1), b;
    AXT_ASSERT_GE(a, 3);
    sys_close(a);
    int s[2]; AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    b = s[0];
    AXT_EXPECT_EQ(b, a);
    close2(s);
}
// AXT-TEST: sp_fd_numbers_lowest_free
// AXT-COVERS: close,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sp_fd_numbers_lowest_free) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(s[1], s[0] + 1);   /* two lowest free descriptors, in order */
    close2(s);
}

/* ================= errors on non-socket / bad fds ================= */
// AXT-TEST: err_enotsock_ebadf
// AXT-COVERS: close,getsockopt,pipe2,read,recvfrom,recvmsg,sendmsg,sendto,shutdown,socketpair
// AXT-ERRNO: getsockopt=EBADF,ENOTSOCK; read=EBADF; recvfrom=EBADF,ENOTSOCK; recvmsg=EBADF,ENOTSOCK; sendmsg=EBADF,ENOTSOCK; sendto=EBADF,ENOTSOCK; shutdown=EBADF,ENOTSOCK
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(err_enotsock_ebadf) {
    int p[2], s[2]; char b[4]; struct ax_iovec iov = { b, 4 }; struct axs_msghdr m = { 0 };
    m.msg_iov = &iov; m.msg_iovlen = 1;
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_ERRNO(sendmsg_(p[1], &m, 0), -AX_ENOTSOCK);
    AXT_EXPECT_ERRNO(recvmsg_(p[0], &m, 0), -AX_ENOTSOCK);
    AXT_EXPECT_ERRNO(snd(p[1], "x", 1, 0), -AX_ENOTSOCK);
    AXT_EXPECT_ERRNO(rcv(p[0], b, 4, 0), -AX_ENOTSOCK);
    AXT_EXPECT_ERRNO(axt_syscall2(AXS_NR_shutdown, p[0], AXS_SHUT_RD), -AX_ENOTSOCK);
    int v, l = 4;
    AXT_EXPECT_ERRNO(getsockopt_(p[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, &l), -AX_ENOTSOCK);
    close2(p);
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    close2(s);   /* now closed */
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(recvmsg_(s[0], &m, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(snd(-1, "x", 1, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(rcv(-1, b, 4, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(axt_syscall2(AXS_NR_shutdown, s[1], AXS_SHUT_RD), -AX_EBADF);
    AXT_EXPECT_ERRNO(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, &l), -AX_EBADF);
    AXT_EXPECT_ERRNO(sys_read(s[0], b, 4), -AX_EBADF);
}

/* ================= getsockopt ================= */
static int sockopt_int(int fd, int lvl, int opt, int *v) { int l = 4; *v = -99; return (int)getsockopt_(fd, lvl, opt, v, &l); }
// AXT-TEST: sockopt_type_domain_protocol
// AXT-COVERS: close,getsockopt,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_type_domain_protocol) {
    int s[2], v;
    static const int types[3] = { AXS_SOCK_STREAM, AXS_SOCK_DGRAM, AXS_SOCK_SEQPACKET };
    for (int i = 0; i < 3; i++) {
        AXT_ASSERT_EQ(sp(types[i], 0, s), 0);
        AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v), 0);   AXT_EXPECT_EQ(v, types[i]);
        AXT_EXPECT_EQ(sockopt_int(s[1], AXS_SOL_SOCKET, AXS_SO_TYPE, &v), 0);   AXT_EXPECT_EQ(v, types[i]);
        AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_DOMAIN, &v), 0); AXT_EXPECT_EQ(v, AXS_AF_UNIX);
        AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_PROTOCOL, &v), 0); AXT_EXPECT_EQ(v, 0);
        AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_ACCEPTCONN, &v), 0); AXT_EXPECT_EQ(v, 0);
        close2(s);
    }
}
// AXT-TEST: sockopt_error_clear_and_bufs
// AXT-COVERS: close,getsockopt,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_error_clear_and_bufs) {
    int s[2], v;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_ERROR, &v), 0); AXT_EXPECT_EQ(v, 0);
    AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_SNDBUF, &v), 0); AXT_EXPECT_TRUE(v > 0);
    AXT_EXPECT_EQ(sockopt_int(s[0], AXS_SOL_SOCKET, AXS_SO_RCVBUF, &v), 0); AXT_EXPECT_TRUE(v > 0);
    close2(s);
}
// AXT-TEST: sockopt_errors
// AXT-COVERS: close,getsockopt,socketpair
// AXT-ERRNO: getsockopt=EFAULT,EINVAL,ENOPROTOOPT,EOPNOTSUPP
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_errors) {
    int s[2], v, l;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_ERRNO(sockopt_int(s[0], AXS_SOL_SOCKET, 9999, &v), -AX_ENOPROTOOPT);
    AXT_EXPECT_ERRNO(sockopt_int(s[0], 12345, AXS_SO_TYPE, &v), -AX_EOPNOTSUPP);   /* unknown level: host answers EOPNOTSUPP */
    l = 4;
    AXT_EXPECT_ERRNO(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, 0, &l), -AX_EFAULT);
    AXT_EXPECT_ERRNO(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, 0), -AX_EFAULT);
    l = -1;
    AXT_EXPECT_ERRNO(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, &l), -AX_EINVAL);   /* negative optlen */
    v = -99; l = 2;   /* short optlen: host truncates the copy and reports the length it wrote */
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_TYPE, &v, &l), 0);
    AXT_EXPECT_EQ(l, 2);
    close2(s);
}
// AXT-TEST: sockopt_peercred
// AXT-COVERS: close,getgid,getpid,getsockopt,getuid,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_peercred) {
    int s[2]; struct axs_ucred u = { -1, 0, 0 }; int l = sizeof u;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_PEERCRED, &u, &l), 0);
    AXT_EXPECT_EQ(l, (int)sizeof u);
    AXT_EXPECT_EQ(u.pid, axt_syscall0(AX_SYS_getpid));
    AXT_EXPECT_EQ((long)u.uid, axt_syscall0(AX_SYS_getuid));
    AXT_EXPECT_EQ((long)u.gid, axt_syscall0(AX_SYS_getgid));
    u.pid = -1; l = sizeof u;
    AXT_EXPECT_EQ(getsockopt_(s[1], AXS_SOL_SOCKET, AXS_SO_PEERCRED, &u, &l), 0);   /* both ends */
    AXT_EXPECT_EQ(u.pid, axt_syscall0(AX_SYS_getpid));
    close2(s);
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    u.pid = -1; l = sizeof u;
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_PEERCRED, &u, &l), 0);   /* works on dgram pairs too */
    AXT_EXPECT_EQ(u.pid, axt_syscall0(AX_SYS_getpid));
    close2(s);
}
static int child_sets_peercred(void) { return 0; }
// AXT-TEST: sockopt_peercred_survives_peer_close
// AXT-COVERS: close,getpid,getsockopt,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_peercred_survives_peer_close) {
    int s[2]; struct axs_ucred u = { -1, 0, 0 }; int l = sizeof u;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    sys_close(s[1]);
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_PEERCRED, &u, &l), 0);   /* creds recorded at creation */
    AXT_EXPECT_EQ(u.pid, axt_syscall0(AX_SYS_getpid));
    sys_close(s[0]);
    (void)child_sets_peercred;
}
// AXT-TEST: sockopt_peercred_forked_peer_pid
// AXT-COVERS: close,fork,getpid,getsockopt,socketpair,wait4
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sockopt_peercred_forked_peer_pid) {
    /* creds are those of the process that called socketpair(), not of whoever holds the fd */
    int s[2]; struct axs_ucred u = { -1, 0, 0 }; int l = sizeof u;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    long pid = axt_spawn(child_sets_peercred);
    AXT_ASSERT_GE(pid, 1);
    AXT_EXPECT_CHILD_OK(pid);
    AXT_EXPECT_EQ(getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_PEERCRED, &u, &l), 0);
    AXT_EXPECT_EQ(u.pid, axt_syscall0(AX_SYS_getpid));
    close2(s);
}

/* ================= getsockname / getpeername / other ops on a pair ================= */
// AXT-TEST: names_unnamed
// AXT-COVERS: close,getpeername,getsockname,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(names_unnamed) {
    int s[2]; unsigned char a[128]; int l = sizeof a;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    memset(a, 0xee, sizeof a);
    AXT_EXPECT_EQ(axt_syscall3(AXS_NR_getsockname, s[0], (long)a, (long)&l), 0);
    AXT_EXPECT_EQ(l, 2);                         /* family only: unnamed */
    AXT_EXPECT_EQ(a[0] | (a[1] << 8), AXS_AF_UNIX);
    l = sizeof a;
    AXT_EXPECT_EQ(axt_syscall3(AXS_NR_getpeername, s[0], (long)a, (long)&l), 0);
    AXT_EXPECT_EQ(l, 2);
    close2(s);
}
// AXT-TEST: ops_on_pair_rejected
// AXT-COVERS: accept,bind,close,connect,listen,socketpair
// AXT-ERRNO: accept=EINVAL; connect=EINVAL; listen=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(ops_on_pair_rejected) {
    int s[2]; unsigned char sa[4] = { AXS_AF_UNIX, 0, 0, 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_listen, s[0], 1, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_accept, s[0], 0, 0), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_connect, s[0], (long)sa, 2), -AX_EINVAL);   /* host: EINVAL (address has no path), not EISCONN */
    AXT_EXPECT_EQ(axt_syscall3(AXS_NR_bind, s[0], (long)sa, 2), 0);   /* host: family-only address AUTOBINDS an abstract name, even on a connected pair. Propose: stage 1 has no bind (ENOSYS or EOPNOTSUPP) */
    close2(s);
}
// AXT-TEST: unconnected_socket_enotconn
// AXT-COVERS: close,getpeername,recvfrom,sendto,shutdown,socket
// AXT-ERRNO: getpeername=ENOTCONN; recvfrom=EINVAL; sendto=ENOTCONN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(unconnected_socket_enotconn) {   /* uses socket(2), not socketpair: only if stage 1 has socket() */
    long fd = axt_syscall3(AXS_NR_socket, AXS_AF_UNIX, AXS_SOCK_STREAM, 0);
    AXT_ASSERT_GE(fd, 3);
    char b[4];
    AXT_EXPECT_ERRNO(snd(fd, "x", 1, 0), -AX_ENOTCONN);
    AXT_EXPECT_ERRNO(rcv(fd, b, 4, 0), -AX_EINVAL);                        /* host: recv on a never-connected stream is EINVAL */
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, fd, AXS_SHUT_RD), 0);   /* host: shutdown on a never-connected unix stream succeeds */
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_getpeername, fd, (long)b, (long)&(int){ 4 }), -AX_ENOTCONN);
    sys_close(fd);
}

/* ================= stream semantics ================= */
// AXT-TEST: stream_coalesces_and_partial_read
// AXT-COVERS: close,recvfrom,socketpair,write
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_coalesces_and_partial_read) {
    int s[2]; char b[16];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "abc", 3), 3);
    AXT_EXPECT_EQ(sys_write(s[0], "def", 3), 3);
    AXT_EXPECT_EQ(sys_write(s[0], "ghij", 4), 4);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 4);        /* partial read of the byte stream */
    AXT_EXPECT_EQ(memcmp(b, "abcd", 4), 0);
    AXT_EXPECT_EQ(rcv(s[1], b, 16, 0), 6);       /* the rest, across the write boundaries */
    AXT_EXPECT_EQ(memcmp(b, "efghij", 6), 0);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 16, 0), -AX_EAGAIN);
    close2(s);
}
// AXT-TEST: stream_zero_length_ops
// AXT-COVERS: close,read,recvfrom,socketpair,write
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_zero_length_ops) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_read(s[0], b, 0), 0);      /* zero-length read with no data: 0, not EAGAIN */
    AXT_EXPECT_EQ(sys_write(s[0], b, 0), 0);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);   /* a zero-length write queued nothing */
    close2(s);
}
// AXT-TEST: stream_eagain_nonblocking
// AXT-COVERS: close,read,recvfrom,socketpair
// AXT-ERRNO: read=EAGAIN; recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_eagain_nonblocking) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, AXS_SOCK_NONBLOCK, s), 0);
    AXT_EXPECT_ERRNO(sys_read(s[0], b, 4), -AX_EAGAIN);
    AXT_EXPECT_ERRNO(axt_syscall6(AXS_NR_recvfrom, s[0], (long)b, 4, 0, 0, 0), -AX_EAGAIN);
    close2(s);
}
// AXT-TEST: stream_fill_partial_write_eagain_drain
// AXT-COVERS: close,poll,recvfrom,sendto,socketpair
// AXT-ERRNO: sendto=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_fill_partial_write_eagain_drain) {
    int s[2]; long total = 0, w, r;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, AXS_SOCK_NONBLOCK, s), 0);
    for (long i = 0; i < (long)sizeof big; i++) big[i] = (char)(i * 7);
    /* one big nonblocking send: host accepts as much as fits (a partial count), never EAGAIN, never 0 */
    w = snd(s[0], big, sizeof big, 0);
    AXT_ASSERT_TRUE(w > 0 && w < (long)sizeof big);
    total = w;
    AXT_EXPECT_ERRNO(snd(s[0], big, 1, 0), -AX_EAGAIN);   /* now full */
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLOUT, 0) & AX_POLLOUT, 0);
    long got = 0, i = 0;
    static char rb[65536];
    for (int it = 0; it < 4096 && got < total; it++) {
        r = rcv(s[1], rb, sizeof rb, 0);
        if (r <= 0) break;
        for (long k = 0; k < r; k++, i++) if (rb[k] != (char)(i * 7)) { AXT_FAIL("byte stream corrupted"); k = r; got = total; r = 0; }
        got += r;
    }
    AXT_EXPECT_EQ(got, total);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLOUT, 0) & AX_POLLOUT, AX_POLLOUT);   /* writable again */
    close2(s);
}
// AXT-TEST: stream_eof_after_peer_close
// AXT-COVERS: close,read,recvfrom,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_eof_after_peer_close) {
    int s[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[1], "xyz", 3), 3);
    sys_close(s[1]);
    AXT_EXPECT_EQ(rcv(s[0], b, 8, 0), 3);        /* data queued before close is still delivered */
    AXT_EXPECT_EQ(rcv(s[0], b, 8, 0), 0);        /* then EOF */
    AXT_EXPECT_EQ(rcv(s[0], b, 8, 0), 0);        /* and EOF is sticky */
    AXT_EXPECT_EQ(sys_read(s[0], b, 8), 0);      /* even for blocking read() (EOF means no wait) */
    sys_close(s[0]);
}
// AXT-TEST: stream_epipe_after_peer_close
// AXT-COVERS: close,rt_sigaction,sendto,socketpair,write
// AXT-ERRNO: sendto=EPIPE; write=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_epipe_after_peer_close) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    sys_close(s[1]);
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AX_EPIPE);   /* MSG_NOSIGNAL: EPIPE without a signal */
    ignore_sigpipe();
    AXT_EXPECT_ERRNO(sys_write(s[0], "x", 1), -AX_EPIPE); /* write(2) with SIGPIPE ignored: EPIPE */
    sys_close(s[0]);
}
// AXT-TEST: stream_poll_events
// AXT-COVERS: close,poll,recvfrom,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_poll_events) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN | AX_POLLOUT, 0), AX_POLLOUT);
    AXT_EXPECT_EQ(sys_write(s[1], "q", 1), 1);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN | AX_POLLOUT, 0), AX_POLLIN | AX_POLLOUT);
    char b[2]; AXT_EXPECT_EQ(rcv(s[0], b, 2, 0), 1);
    sys_close(s[1]);
    long ev = poll1(s[0], AX_POLLIN, 0);
    AXT_EXPECT_EQ(ev & (AX_POLLIN | AX_POLLHUP), AX_POLLIN | AX_POLLHUP);   /* EOF: readable and hung up */
    AXT_EXPECT_EQ(ev & AX_POLLERR, 0);
    sys_close(s[0]);
}
// AXT-TEST: stream_poll_timeout_bounded
// AXT-COVERS: close,poll,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_poll_timeout_bounded) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN, 20), 0);   /* nothing to read: times out with 0 events */
    close2(s);
}
// AXT-TEST: stream_peek_and_fionread
// AXT-COVERS: close,ioctl,recvfrom,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_peek_and_fionread) {
    int s[2]; char b[8]; int n = -1;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "hello", 5), 5);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, AXS_MSG_PEEK), 5);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, AXS_MSG_PEEK), 5);   /* still there */
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_ioctl, s[1], AX_FIONREAD, (long)&n), 0);
    AXT_EXPECT_EQ(n, 5);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 5);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_ioctl, s[1], AX_FIONREAD, (long)&n), 0);
    AXT_EXPECT_EQ(n, 0);
    close2(s);
}
// AXT-TEST: stream_dup_keeps_endpoint_open
// AXT-COVERS: close,dup,recvfrom,socketpair,write
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_dup_keeps_endpoint_open) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    long d = axt_syscall1(AX_SYS_dup, s[1]);
    AXT_ASSERT_GE(d, 3);
    sys_close(s[1]);                              /* the dup still holds the endpoint: no EOF, no EPIPE */
    AXT_EXPECT_EQ(sys_write(s[0], "k", 1), 1);
    AXT_EXPECT_EQ(rcv(d, b, 4, 0), 1);
    AXT_EXPECT_ERRNO(rcv(s[0], b, 4, 0), -AX_EAGAIN);
    sys_close(d);                                 /* last ref gone: now EOF */
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 0);
    sys_close(s[0]);
}

/* ---- shutdown halves ---- */
// AXT-TEST: shutdown_wr_gives_peer_eof
// AXT-COVERS: close,recvfrom,sendto,shutdown,socketpair,write
// AXT-ERRNO: sendto=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(shutdown_wr_gives_peer_eof) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "m", 1), 1);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_WR), 0);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);         /* queued data first */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 0);         /* then EOF */
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AX_EPIPE);   /* shut write half */
    AXT_EXPECT_EQ(sys_write(s[1], "r", 1), 1);    /* the reverse direction is still open */
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 1);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_WR), 0);   /* repeating is fine */
    close2(s);
}
// AXT-TEST: shutdown_rd_semantics
// AXT-COVERS: close,recvfrom,sendto,shutdown,socketpair,write
// AXT-ERRNO: sendto=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(shutdown_rd_semantics) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_RD), 0);
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 0);                 /* local read side reports EOF */
    AXT_EXPECT_ERRNO(snd(s[1], "x", 1, 0), -AX_EPIPE);    /* peer's writes now fail */
    AXT_EXPECT_EQ(sys_write(s[0], "w", 1), 1);            /* local write half unaffected */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    close2(s);
}
// AXT-TEST: shutdown_rdwr_and_errors
// AXT-COVERS: close,recvfrom,sendto,shutdown,socketpair
// AXT-ERRNO: sendto=EPIPE; shutdown=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(shutdown_rdwr_and_errors) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_ERRNO(axt_syscall2(AXS_NR_shutdown, s[0], 3), -AX_EINVAL);
    AXT_EXPECT_ERRNO(axt_syscall2(AXS_NR_shutdown, s[0], -1), -AX_EINVAL);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_RDWR), 0);
    char b[2];
    AXT_EXPECT_EQ(rcv(s[0], b, 2, 0), 0);
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AX_EPIPE);
    AXT_EXPECT_EQ(rcv(s[1], b, 2, 0), 0);                 /* peer sees EOF */
    sys_close(s[1]);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_RDWR), 0);   /* after peer close: still 0 */
    sys_close(s[0]);
}
// AXT-TEST: shutdown_dgram
// AXT-COVERS: close,recvfrom,sendto,shutdown,socketpair
// AXT-ERRNO: sendto=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(shutdown_dgram) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[0], AXS_SHUT_WR), 0);
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AX_EPIPE);
    AXT_EXPECT_EQ(snd(s[1], "y", 1, 0), 1);               /* the other direction still works */
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 1);
    close2(s);
}

/* ================= datagram semantics ================= */
// AXT-TEST: dgram_boundaries
// AXT-COVERS: close,recvfrom,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_boundaries) {
    int s[2]; char b[32];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "aaa", 3, 0), 3);
    AXT_EXPECT_EQ(snd(s[0], "bb", 2, 0), 2);
    AXT_EXPECT_EQ(rcv(s[1], b, 32, 0), 3);        /* one message per receive, never merged */
    AXT_EXPECT_EQ(rcv(s[1], b, 32, 0), 2);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 32, 0), -AX_EAGAIN);
    close2(s);
}
// AXT-TEST: dgram_truncation
// AXT-COVERS: close,recvfrom,recvmsg,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_truncation) {
    int s[2]; char b[16]; struct ax_iovec iov = { b, 4 }; struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "0123456789", 10, 0), 10);
    m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_flags = 0x5a5a;
    AXT_EXPECT_EQ(recvmsg_(s[1], &m, 0), 4);      /* returns the bytes copied */
    AXT_EXPECT_EQ(m.msg_flags, AXS_MSG_TRUNC);    /* flag set, and the garbage we preset was cleared */
    AXT_EXPECT_EQ(memcmp(b, "0123", 4), 0);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 16, 0), -AX_EAGAIN);   /* the rest was discarded */
    /* with MSG_TRUNC in flags the return value is the REAL length */
    AXT_EXPECT_EQ(snd(s[0], "0123456789", 10, 0), 10);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, AXS_MSG_TRUNC), 10);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 16, 0), -AX_EAGAIN);
    /* exact fit: no MSG_TRUNC flag */
    AXT_EXPECT_EQ(snd(s[0], "abcd", 4, 0), 4);
    iov.iov_len = 4; m.msg_flags = 0x5a5a;
    AXT_EXPECT_EQ(recvmsg_(s[1], &m, 0), 4);
    AXT_EXPECT_EQ(m.msg_flags, 0);
    close2(s);
}
// AXT-TEST: dgram_peek_trunc
// AXT-COVERS: close,ioctl,recvfrom,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_peek_trunc) {
    int s[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "0123456789", 10, 0), 10);
    AXT_EXPECT_EQ(rcv(s[1], b, 0, AXS_MSG_PEEK | AXS_MSG_TRUNC), 10);   /* size probe: peek with zero buffer */
    AXT_EXPECT_EQ(rcv(s[1], b, 8, AXS_MSG_PEEK), 8);
    int n = -1;
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_ioctl, s[1], AX_FIONREAD, (long)&n), 0);
    AXT_EXPECT_EQ(n, 10);                          /* FIONREAD on dgram = size of the next datagram */
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 8);          /* consumed now */
    AXT_EXPECT_ERRNO(rcv(s[1], b, 8, 0), -AX_EAGAIN);
    close2(s);
}
// AXT-TEST: dgram_empty_message
// AXT-COVERS: close,poll,recvfrom,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_empty_message) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[0], "", 0, 0), 0);        /* an empty datagram is a real message */
    AXT_EXPECT_EQ(poll1(s[1], AX_POLLIN, 0) & AX_POLLIN, AX_POLLIN);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 0);          /* returns 0, consuming it (not EOF) */
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);   /* a second receive finds nothing */
    close2(s);
}
// AXT-TEST: dgram_peer_close
// AXT-COVERS: close,poll,recvfrom,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN; sendto=ECONNREFUSED
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_peer_close) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(snd(s[1], "last", 4, 0), 4);
    sys_close(s[1]);
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 4);          /* queued datagram survives peer close */
    AXT_EXPECT_ERRNO(rcv(s[0], b, 4, 0), -AX_EAGAIN);   /* NOT EOF: a dgram pair never reports EOF, an empty queue is EAGAIN even after peer close */
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN, 0) & (AX_POLLIN | AX_POLLHUP), 0);   /* and poll shows nothing: peer close is invisible on a dgram pair */
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AXS_ECONNREFUSED);   /* dgram send to a closed peer: ECONNREFUSED, not EPIPE */
    sys_close(s[0]);
}
// AXT-TEST: dgram_emsgsize
// AXT-COVERS: close,recvfrom,sendto,socketpair
// AXT-ERRNO: recvfrom=EAGAIN; sendto=EMSGSIZE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_emsgsize) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_ERRNO(snd(s[0], big, sizeof big, 0), -AX_EMSGSIZE);   /* larger than sndbuf-ish limit */
    char b[4]; AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);
    close2(s);
}
// AXT-TEST: dgram_queue_full_eagain_order
// AXT-COVERS: close,poll,recvfrom,sendto,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(dgram_queue_full_eagain_order) {
    int s[2]; char m[64], r[64]; long sent = 0, w;
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, AXS_SOCK_NONBLOCK, s), 0);
    for (int i = 0; i < 100000; i++) {
        m[0] = (char)i; memset(m + 1, 'q', 63);
        w = snd(s[0], m, 64, 0);
        if (w == -AX_EAGAIN) break;
        AXT_ASSERT_EQ(w, 64);
        sent++;
    }
    AXT_ASSERT_TRUE(sent > 0 && sent < 100000);    /* queue is bounded; host stops with EAGAIN */
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLOUT, 0) & AX_POLLOUT, 0);
    long ok = 0;
    for (long i = 0; i < sent; i++) {
        long n = rcv(s[1], r, 64, 0);
        if (n != 64 || r[0] != (char)i) break;
        ok++;
    }
    AXT_EXPECT_EQ(ok, sent);                       /* FIFO, nothing lost, nothing duplicated */
    AXT_EXPECT_EQ(snd(s[0], m, 64, 0), 64);        /* writable again */
    close2(s);
}

/* ================= sendmsg / recvmsg iovec edge cases ================= */
// AXT-TEST: iov_scatter_gather_stream
// AXT-COVERS: close,recvmsg,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_scatter_gather_stream) {
    int s[2]; char r1[3], r2[16];
    struct ax_iovec w[3] = { { "ab", 2 }, { "", 0 }, { "cdef", 4 } };
    struct ax_iovec rv[2] = { { r1, 3 }, { r2, 16 } };
    struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    m.msg_iov = w; m.msg_iovlen = 3;
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 6);
    struct axs_msghdr q = { 0 }; q.msg_iov = rv; q.msg_iovlen = 2;
    AXT_EXPECT_EQ(recvmsg_(s[1], &q, 0), 6);
    AXT_EXPECT_EQ(memcmp(r1, "abc", 3), 0);
    AXT_EXPECT_EQ(memcmp(r2, "def", 3), 0);
    close2(s);
}
// AXT-TEST: iov_gather_dgram_one_message
// AXT-COVERS: close,recvfrom,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_gather_dgram_one_message) {
    int s[2]; char r[16];
    struct ax_iovec w[2] = { { "ab", 2 }, { "cd", 2 } };
    struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    m.msg_iov = w; m.msg_iovlen = 2;
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 4);
    AXT_EXPECT_EQ(rcv(s[1], r, 16, 0), 4);         /* both iovecs form ONE datagram */
    AXT_EXPECT_EQ(memcmp(r, "abcd", 4), 0);
    close2(s);
}
// AXT-TEST: iov_count_zero
// AXT-COVERS: close,poll,recvfrom,recvmsg,sendmsg,socketpair,write
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_count_zero) {
    int s[2]; struct axs_msghdr m = { 0 }; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    m.msg_iov = 0; m.msg_iovlen = 0;
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 0);       /* iovlen 0 is legal, sends nothing */
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);
    AXT_EXPECT_EQ(sys_write(s[0], "p", 1), 1);
    AXT_EXPECT_EQ(recvmsg_(s[1], &m, 0), 0);       /* receives 0 bytes, does not consume */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    close2(s);
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 0);       /* on dgram this queues an EMPTY datagram */
    AXT_EXPECT_EQ(poll1(s[1], AX_POLLIN, 0) & AX_POLLIN, AX_POLLIN);
    close2(s);
}
// AXT-TEST: iov_bad_pointers
// AXT-COVERS: close,recvfrom,recvmsg,sendmsg,sendto,socketpair,write
// AXT-ERRNO: recvmsg=EAGAIN,EFAULT; sendmsg=EFAULT; sendto=EFAULT; write=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_bad_pointers) {
    int s[2]; char b[4]; struct ax_iovec iov; struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_sendmsg, s[0], 0, AXS_MSG_NOSIGNAL), -AX_EFAULT);   /* NULL msghdr */
    AXT_EXPECT_ERRNO(axt_syscall3(AXS_NR_recvmsg, s[0], 1, AXS_MSG_DONTWAIT), -AX_EFAULT);
    m.msg_iov = (struct ax_iovec *)1; m.msg_iovlen = 1;   /* bad iovec array */
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(recvmsg_(s[1], &m, 0), -AX_EFAULT);
    iov.iov_base = (void *)1; iov.iov_len = 4;            /* bad buffer */
    m.msg_iov = &iov; m.msg_iovlen = 1;
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(snd(s[0], (void *)1, 4, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(sys_write(s[0], (void *)1, 4), -AX_EFAULT);
    AXT_EXPECT_EQ(sys_write(s[0], "w", 1), 1);            /* socket still healthy: the failed sends queued nothing */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    AXT_EXPECT_ERRNO(recvmsg_(s[1], &m, 0), -AX_EAGAIN);  /* nothing queued: EAGAIN wins, the bad buffer is only noticed once data exists */
    close2(s);
}
// AXT-TEST: iov_bad_pointers_with_data_pending
// AXT-COVERS: close,recvfrom,recvmsg,socketpair,write
// AXT-ERRNO: recvmsg=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_bad_pointers_with_data_pending) {
    int s[2]; struct ax_iovec iov = { (void *)1, 4 }; struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "data", 4), 4);
    m.msg_iov = &iov; m.msg_iovlen = 1;
    AXT_EXPECT_ERRNO(recvmsg_(s[1], &m, 0), -AX_EFAULT);
    char b[8];
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 4);                 /* the data must NOT have been lost by the failed recv */
    AXT_EXPECT_EQ(memcmp(b, "data", 4), 0);
    close2(s);
}
// AXT-TEST: iov_limits
// AXT-COVERS: close,recvmsg,sendmsg,socketpair
// AXT-ERRNO: recvmsg=EMSGSIZE; sendmsg=EINVAL,EMSGSIZE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_limits) {
    int s[2]; char b[4]; struct ax_iovec iov = { b, 4 }; struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    m.msg_iov = &iov; m.msg_iovlen = AXS_UIO_MAXIOV + 1;
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EMSGSIZE);    /* more than UIO_MAXIOV entries */
    AXT_EXPECT_ERRNO(recvmsg_(s[1], &m, 0), -AX_EMSGSIZE);
    iov.iov_len = (unsigned long)-1;                          /* a single length that is negative as ssize_t */
    m.msg_iovlen = 1;
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EINVAL);
    iov.iov_len = 0x7fffffffffffffffUL;                       /* huge but not negative: bad buffer length reaches EFAULT or clamps */
    long r = sendmsg_(s[0], &m, 0);
    AXT_EXPECT_TRUE(r == -AX_EFAULT || r == -AX_EINVAL || r == -AX_EMSGSIZE || r >= 0);
    close2(s);
}
// AXT-TEST: iov_total_length_overflow
// AXT-COVERS: close,recvmsg,sendmsg,socketpair
// AXT-ERRNO: recvmsg=EFAULT; sendmsg=EFAULT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(iov_total_length_overflow) {
    int s[2]; char b[4]; struct ax_iovec iov[2] = { { b, 0x7ffffffffffff000UL }, { b, 0x7ffffffffffff000UL } };
    struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    m.msg_iov = iov; m.msg_iovlen = 2;                         /* sum exceeds SSIZE_MAX */
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EFAULT);       /* host: lengths are clamped (MAX_RW_COUNT), then the bad span faults */
    AXT_EXPECT_ERRNO(recvmsg_(s[1], &m, 0), -AX_EFAULT);   /* iovec is validated before the empty queue is looked at */
    close2(s);
}
// AXT-TEST: msg_flags_output_cleared
// AXT-COVERS: close,recvmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(msg_flags_output_cleared) {
    int s[2]; char b[4]; struct ax_iovec iov = { b, 4 }; struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "z", 1), 1);
    m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_flags = 0x7fff;
    AXT_EXPECT_EQ(recvmsg_(s[1], &m, 0), 1);
    AXT_EXPECT_EQ(m.msg_flags, 0);
    AXT_EXPECT_EQ(m.msg_controllen, 0);                        /* no control buffer given, none reported */
    close2(s);
}

/* ================= SCM_RIGHTS ================= */
// AXT-TEST: scm_pass_pipe
// AXT-COVERS: close,pipe2,read,recvmsg,sendmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_pass_pipe) {
    int s[2], p[2], got, fl, rfd[4]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "F", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 4, &got, &fl, 0, -1), 1);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_EQ(fl, 0);
    AXT_EXPECT_TRUE(rfd[0] >= 3 && rfd[0] != p[0] && rfd[0] != p[1]);   /* a NEW descriptor number */
    AXT_EXPECT_EQ(sys_write(p[1], "pipe", 4), 4);
    AXT_EXPECT_EQ(sys_read(rfd[0], b, 4), 4);                           /* same open file as p[0] */
    AXT_EXPECT_EQ(memcmp(b, "pipe", 4), 0);
    AXT_EXPECT_EQ(sys_write(p[1], "more", 4), 4);
    AXT_EXPECT_EQ(sys_close(p[0]), 0);                                  /* closing the original ... */
    AXT_EXPECT_EQ(sys_read(rfd[0], b, 4), 4);                           /* ... leaves the received fd usable */
    sys_close(rfd[0]); sys_close(p[1]); close2(s);
}
// AXT-TEST: scm_pass_file_shares_offset
// AXT-COVERS: close,lseek,open,recvmsg,sendmsg,socketpair,unlink,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_pass_file_shares_offset) {
    AXT_NEEDS_SCRATCH();   /* creates a file in axt_dir; skipped under -DAXT_NO_SCRATCH */
    int s[2], got, rfd[2]; char b[8], path[300];
    AXT_ASSERT_EQ(axt_path(path, sizeof path, "f"), 0);
    long f = axt_syscall3(AX_SYS_open, (long)path, AX_O_RDWR | AX_O_CREAT, 0600);
    AXT_ASSERT_GE(f, 3);
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "F", 1, (int *)&(int){ (int)f }, 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 8, rfd, 2, &got, 0, 0, -1), 1);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_EQ(sys_write(f, "abc", 3), 3);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, rfd[0], 0, AX_SEEK_CUR), 3);   /* ONE open file description: shared offset */
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, rfd[0], 0, AX_SEEK_SET), 0);
    AXT_EXPECT_EQ(axt_syscall3(AX_SYS_lseek, f, 0, AX_SEEK_CUR), 0);
    sys_close(rfd[0]); sys_close(f); close2(s);
    AXT_EXPECT_EQ(axt_syscall1(AX_SYS_unlink, (long)path), 0);
}
// AXT-TEST: scm_received_fd_flags
// AXT-COVERS: close,fcntl,pipe2,recvmsg,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_received_fd_flags) {
    int s[2], p[2], got, rfd[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(axt_syscall2(AX_SYS_pipe2, (long)p, AX_O_CLOEXEC), 0);   /* sender's fd HAS close-on-exec */
    AXT_EXPECT_EQ(fcntl_(p[0], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    /* default: the received fd does NOT inherit close-on-exec */
    AXT_EXPECT_EQ(send_fds(s[0], "a", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, 0, 0, -1), 1);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_EQ(fcntl_(rfd[0], AX_F_GETFD, 0), 0);
    sys_close(rfd[0]);
    /* MSG_CMSG_CLOEXEC sets it */
    AXT_EXPECT_EQ(send_fds(s[0], "b", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, 0, AXS_MSG_CMSG_CLOEXEC, -1), 1);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_EQ(fcntl_(rfd[0], AX_F_GETFD, 0), AX_FD_CLOEXEC);
    /* O_NONBLOCK lives on the open file description, so it is shared, not set per received fd */
    AXT_EXPECT_EQ(fcntl_(rfd[0], AX_F_GETFL, 0) & AX_O_NONBLOCK, 0);
    sys_close(rfd[0]); close2(p); close2(s);
}
// AXT-TEST: scm_multiple_fds_one_message
// AXT-COVERS: close,pipe2,read,recvmsg,sendmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_multiple_fds_one_message) {
    int s[2], p[2], q[2], r[2], fds[3], got, rfd[8]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0); AXT_ASSERT_EQ(pipe_(q), 0); AXT_ASSERT_EQ(pipe_(r), 0);
    fds[0] = p[1]; fds[1] = q[1]; fds[2] = r[1];
    AXT_EXPECT_EQ(send_fds(s[0], "M", 1, fds, 3, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 8, &got, 0, 0, -1), 1);
    AXT_ASSERT_EQ(got, 3);                                              /* order preserved: rfd[i] <-> fds[i] */
    AXT_EXPECT_EQ(sys_write(rfd[1], "Q", 1), 1);
    AXT_EXPECT_EQ(sys_read(q[0], b, 4), 1);
    AXT_EXPECT_EQ(b[0], 'Q');
    AXT_EXPECT_EQ(sys_write(rfd[2], "R", 1), 1);
    AXT_EXPECT_EQ(sys_read(r[0], b, 4), 1);
    AXT_EXPECT_EQ(b[0], 'R');
    AXT_EXPECT_EQ(sys_write(rfd[0], "P", 1), 1);
    AXT_EXPECT_EQ(sys_read(p[0], b, 4), 1);
    AXT_EXPECT_EQ(b[0], 'P');
    for (int i = 0; i < 3; i++) sys_close(rfd[i]);
    close2(p); close2(q); close2(r); close2(s);
}
// AXT-TEST: scm_max_fd_limit
// AXT-COVERS: close,pipe2,recvfrom,recvmsg,sendmsg,socketpair
// AXT-ERRNO: recvfrom=EAGAIN; sendmsg=EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_max_fd_limit) {
    int s[2], p[2], fds[260], got, rfd[260]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    for (int i = 0; i < 260; i++) fds[i] = p[0];
    AXT_EXPECT_ERRNO(send_fds(s[0], "x", 1, fds, AXS_SCM_MAX_FD + 1, 0), -AX_EINVAL);   /* 254 > SCM_MAX_FD */
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);                                       /* nothing was queued */
    long r = send_fds(s[0], "x", 1, fds, AXS_SCM_MAX_FD, 0);
    AXT_EXPECT_EQ(r, 1);                                                                   /* exactly 253 is allowed */
    if (r == 1) {
        AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 260, &got, 0, 0, -1), 1);
        AXT_EXPECT_EQ(got, AXS_SCM_MAX_FD);
        for (int i = 0; i < got; i++) sys_close(rfd[i]);
    }
    close2(p); close2(s);
}
// AXT-TEST: scm_zero_payload_with_fds
// AXT-COVERS: close,pipe2,recvmsg,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_zero_payload_with_fds) {
    int s[2], p[2], got, rfd[2]; char b[4];
    AXT_ASSERT_EQ(pipe_(p), 0);
    /* dgram: an empty datagram carrying a descriptor is delivered, recv returns 0 with the fd */
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "", 0, &p[0], 1, 0), 0);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, 0, 0, -1), 0);
    AXT_EXPECT_EQ(got, 1);
    if (got == 1) sys_close(rfd[0]);
    close2(s);
    /* stream: zero-byte send with fds. Host Linux sends the fds anyway (a 0-byte stream skb); recv returns 0 + fd ... or
     * blocks/EAGAINs. Probed result recorded here: the fd is NOT delivered (the send returns 0, nothing queued). */
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    long w = send_fds(s[0], "", 0, &p[0], 1, 0);
    AXT_EXPECT_EQ(w, 0);
    long r = recv_fds(s[1], b, 4, rfd, 2, &got, 0, 0, -1);
    AXT_EXPECT_ERRNO(r, -AX_EAGAIN);
    close2(s); close2(p);
}
// AXT-TEST: scm_ctrunc_small_buffer
// AXT-COVERS: close,pipe2,read,recvmsg,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_ctrunc_small_buffer) {
    int s[2], p[2], q[2], r_[2], fds[3], got, rfd[8], fl; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0); AXT_ASSERT_EQ(pipe_(q), 0); AXT_ASSERT_EQ(pipe_(r_), 0);
    fds[0] = p[1]; fds[1] = q[1]; fds[2] = r_[1];
    /* control buffer fits only 2 of 3 fds: the first 2 are delivered, MSG_CTRUNC is set, the 3rd is closed by the kernel */
    AXT_EXPECT_EQ(send_fds(s[0], "C", 1, fds, 3, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 8, &got, &fl, 0, (long)CMSG_SPACE_(8)), 1);
    AXT_EXPECT_EQ(got, 2);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    for (int i = 0; i < got; i++) sys_close(rfd[i]);
    /* zero-length control buffer: all fds dropped (closed), CTRUNC set, data still delivered */
    AXT_EXPECT_EQ(send_fds(s[0], "D", 1, fds, 3, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 8, &got, &fl, 0, 0), 1);
    AXT_EXPECT_EQ(got, 0);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    /* too small for even a header */
    AXT_EXPECT_EQ(send_fds(s[0], "E", 1, fds, 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 8, &got, &fl, 0, 8), 1);
    AXT_EXPECT_EQ(got, 0);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    /* a truncated-away fd must not leak: closing every write end we hold plus the received ones must give EOF on r_[0] */
    sys_close(r_[1]);
    AXT_EXPECT_EQ(sys_read(r_[0], b, 4), 0);   /* only our own write end existed besides the closed in-flight copy */
    close2(p); close2(q); sys_close(r_[0]); close2(s);
}
// AXT-TEST: scm_receiver_closed_with_fds_in_flight
// AXT-COVERS: close,pipe2,poll,read,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_receiver_closed_with_fds_in_flight) {
    int s[2], p[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "L", 1, &p[1], 1, 0), 1);   /* write end now in flight inside the socket queue */
    sys_close(p[1]);                                          /* only the in-flight reference keeps the pipe writable */
    AXT_EXPECT_EQ(poll1(p[0], AX_POLLIN, 0), 0);               /* in-flight fd still counts as a writer: no HUP yet, never read() here (would block) */
    sys_close(s[1]);                                          /* receiver closes with the fd still queued: kernel must drop it */
    AXT_EXPECT_EQ(poll1(p[0], AX_POLLIN, 200) & AX_POLLHUP, AX_POLLHUP);   /* writer gone: HUP, no leaked reference */
    AXT_EXPECT_EQ(sys_read(p[0], b, 4), 0);
    sys_close(s[0]);
    sys_close(p[0]);
}
// AXT-TEST: scm_send_to_closed_peer
// AXT-COVERS: close,pipe2,sendmsg,socketpair
// AXT-ERRNO: sendmsg=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_send_to_closed_peer) {
    int s[2], p[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    sys_close(s[1]);
    AXT_EXPECT_ERRNO(send_fds(s[0], "x", 1, &p[0], 1, 0), -AX_EPIPE);
    AXT_EXPECT_EQ(sys_close(p[0]), 0);                        /* fd was not consumed by the failed send */
    AXT_EXPECT_EQ(sys_close(p[1]), 0);
    sys_close(s[0]);
    (void)b;
}
// AXT-TEST: scm_pass_socket_itself
// AXT-COVERS: close,recvfrom,recvmsg,sendmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_pass_socket_itself) {
    int s[2], got, rfd[2], fl; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "S", 1, &s[0], 1, 0), 1);   /* send an end of the socket over itself */
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, &fl, 0, -1), 1);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_TRUE(rfd[0] != s[0]);
    AXT_EXPECT_EQ(sys_write(rfd[0], "w", 1), 1);              /* the received fd IS the first endpoint */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    sys_close(rfd[0]);
    /* in-flight cycle: send both ends over each other, then close everything: must not hang or leak (kernel GC) */
    AXT_EXPECT_EQ(send_fds(s[0], "1", 1, &s[1], 1, 0), 1);
    AXT_EXPECT_EQ(send_fds(s[1], "2", 1, &s[0], 1, 0), 1);
    close2(s);
}
// AXT-TEST: scm_bad_fd
// AXT-COVERS: close,pipe2,recvfrom,sendmsg,socketpair
// AXT-ERRNO: recvfrom=EAGAIN; sendmsg=EBADF
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_bad_fd) {
    int s[2], bad[2] = { -1, 0 }, closed[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(closed), 0);
    close2(closed);
    AXT_EXPECT_ERRNO(send_fds(s[0], "x", 1, bad, 1, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(send_fds(s[0], "x", 1, &closed[0], 1, 0), -AX_EBADF);
    int mix[2] = { s[0], closed[1] };                          /* one good, one bad: whole send fails */
    AXT_EXPECT_ERRNO(send_fds(s[0], "x", 1, mix, 2, 0), -AX_EBADF);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);          /* and no payload byte was queued */
    close2(s);
}
// AXT-TEST: scm_malformed_cmsg
// AXT-COVERS: close,pipe2,recvfrom,recvmsg,sendmsg,socketpair
// AXT-ERRNO: recvfrom=EAGAIN; sendmsg=EFAULT,EINVAL
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_malformed_cmsg) {
    int s[2], p[2], got, rfd[4], fl; char b[4]; struct ax_iovec iov = { "x", 1 };
    unsigned char cb[64] __attribute__((aligned(8)));
    struct axs_cmsghdr *c = (struct axs_cmsghdr *)cb;
    struct axs_msghdr m = { 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_control = cb;
    /* --- rejected with EINVAL, nothing queued --- */
    memset(cb, 0, sizeof cb); c->cmsg_level = AXS_SOL_SOCKET; c->cmsg_type = AXS_SCM_RIGHTS; c->cmsg_len = 8;   /* shorter than a header */
    memcpy(CMSG_DATA_(c), &p[0], 4); m.msg_controllen = CMSG_SPACE_(4);
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EINVAL);
    memset(cb, 0, sizeof cb); c->cmsg_level = AXS_SOL_SOCKET; c->cmsg_type = AXS_SCM_RIGHTS; c->cmsg_len = CMSG_LEN_(4);   /* runs past msg_controllen */
    m.msg_controllen = 16;
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EINVAL);
    memset(cb, 0, sizeof cb); c->cmsg_level = AXS_SOL_SOCKET; c->cmsg_type = 99; c->cmsg_len = CMSG_LEN_(4);   /* unknown type at SOL_SOCKET */
    m.msg_controllen = CMSG_SPACE_(4);
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EINVAL);
    m.msg_control = (void *)1; m.msg_controllen = 24;                      /* bad control pointer */
    AXT_EXPECT_ERRNO(sendmsg_(s[0], &m, 0), -AX_EFAULT);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);                       /* none of the failures queued data */
    /* --- ACCEPTED by the host (lenient): record, and propose stricter for Axiovarn --- */
    m.msg_control = cb;
    memset(cb, 0, sizeof cb); c->cmsg_level = AXS_SOL_SOCKET; c->cmsg_type = AXS_SCM_RIGHTS; c->cmsg_len = CMSG_LEN_(6);   /* 6 data bytes: rounded DOWN to 1 fd */
    memcpy(CMSG_DATA_(c), &p[0], 4); m.msg_controllen = CMSG_SPACE_(8);
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 4, &got, &fl, 0, -1), 1);
    AXT_EXPECT_EQ(got, 1);
    if (got > 0) sys_close(rfd[0]);
    memset(cb, 0, sizeof cb); c->cmsg_level = 12345; c->cmsg_type = AXS_SCM_RIGHTS; c->cmsg_len = CMSG_LEN_(4);   /* unknown level: cmsg ignored */
    m.msg_controllen = CMSG_SPACE_(4);
    AXT_EXPECT_EQ(sendmsg_(s[0], &m, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 4, &got, &fl, 0, -1), 1);
    AXT_EXPECT_EQ(got, 0);
    close2(p); close2(s);
}
// AXT-TEST: scm_dgram_rights_and_truncated_payload
// AXT-COVERS: close,pipe2,read,recvmsg,sendmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_dgram_rights_and_truncated_payload) {
    int s[2], p[2], got, rfd[2], fl; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "0123456789", 10, &p[1], 1, 0), 10);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, &fl, 0, -1), 4);   /* payload truncated, descriptors still delivered */
    AXT_EXPECT_EQ(fl & AXS_MSG_TRUNC, AXS_MSG_TRUNC);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, 0);
    AXT_ASSERT_EQ(got, 1);
    AXT_EXPECT_EQ(sys_write(rfd[0], "w", 1), 1);
    AXT_EXPECT_EQ(sys_read(p[0], b, 8), 1);
    sys_close(rfd[0]); close2(p); close2(s);
}
// AXT-TEST: scm_stream_fds_do_not_merge_with_next_bytes
// AXT-COVERS: close,pipe2,read,recvfrom,recvmsg,sendmsg,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_stream_fds_do_not_merge_with_next_bytes) {
    int s[2], p[2], got, rfd[2], fl; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "A", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(sys_write(s[0], "B", 1), 1);
    /* one big receive: stops after the byte that carried the descriptors, even though 'B' is queued */
    AXT_EXPECT_EQ(recv_fds(s[1], b, 8, rfd, 2, &got, &fl, 0, -1), 1);
    AXT_EXPECT_EQ(b[0], 'A');
    AXT_EXPECT_EQ(got, 1);
    AXT_EXPECT_EQ(rcv(s[1], b, 8, 0), 1);
    AXT_EXPECT_EQ(b[0], 'B');
    /* and a receive WITHOUT a control buffer gets the data but loses (closes) the fds, with CTRUNC */
    AXT_EXPECT_EQ(send_fds(s[0], "C", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 8, rfd, 2, &got, &fl, 0, 0), 1);
    AXT_EXPECT_EQ(got, 0);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    /* plain read() on a socket with a pending descriptor: fds silently dropped */
    AXT_EXPECT_EQ(send_fds(s[0], "D", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(sys_read(s[1], b, 8), 1);
    sys_close(rfd[0]); close2(p); close2(s);
}

/* ================= misc observed deviations candidates ================= */
// AXT-TEST: msg_oob_on_unix_stream_probe
// AXT-COVERS: close,recvfrom,sendto,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(msg_oob_on_unix_stream_probe) {
    /* Recorded so the doc can propose a cut: MSG_OOB is accepted on AF_UNIX stream by modern host Linux (>= 5.15)
     * and rejected with EOPNOTSUPP by older ones. Only the 'one byte of OOB data' case is asserted here. */
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    long r = snd(s[0], "!", 1, 0x1 /* MSG_OOB */);
    AXT_EXPECT_TRUE(r == 1 || r == -AX_EOPNOTSUPP);
    long d = snd(s[0], "d", 1, 0);
    AXT_EXPECT_EQ(d, 1);
    long q = rcv(s[1], b, 4, 0x1);
    AXT_EXPECT_TRUE(q == 1 || q == -AX_EINVAL || q == -AX_EOPNOTSUPP);
    close2(s);
}
// AXT-TEST: msg_peek_on_dgram_does_not_consume_cmsg
// AXT-COVERS: close,pipe2,recvmsg,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(msg_peek_on_dgram_does_not_consume_cmsg) {
    int s[2], p[2], got, rfd[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "k", 1, &p[0], 1, 0), 1);
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, 0, AXS_MSG_PEEK, -1), 1);   /* peek installs a COPY of the fd */
    AXT_EXPECT_EQ(got, 1);
    if (got == 1) sys_close(rfd[0]);
    got = 0;
    AXT_EXPECT_EQ(recv_fds(s[1], b, 4, rfd, 2, &got, 0, 0, -1), 1);              /* real receive still has the fd */
    AXT_EXPECT_EQ(got, 1);
    if (got == 1) sys_close(rfd[0]);
    close2(p); close2(s);
}

/* ================= additions asked for by L10 / L10-W01 (all bounded, no faults) ================= */
// AXT-TEST: lseek_on_socket_espipe
// AXT-COVERS: close,lseek,socketpair
// AXT-ERRNO: lseek=ESPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(lseek_on_socket_espipe) {
    int s[2];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, s[0], 0, AX_SEEK_CUR), -AX_ESPIPE);
    AXT_EXPECT_ERRNO(axt_syscall3(AX_SYS_lseek, s[1], 0, AX_SEEK_SET), -AX_ESPIPE);
    close2(s);
}
// AXT-TEST: stream_close_with_unread_data_gives_econnreset
// AXT-COVERS: close,recvfrom,sendto,socketpair,write
// AXT-ERRNO: recvfrom=ECONNRESET; sendto=EPIPE
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_close_with_unread_data_gives_econnreset) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[0], "u", 1), 1);   /* s[1] never reads it */
    sys_close(s[1]);                              /* close with unread data in ITS receive queue */
    AXT_EXPECT_ERRNO(rcv(s[0], b, 4, 0), -AX_ECONNRESET);   /* survivor: reset, once ... */
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 0);                     /* ... then plain EOF */
    AXT_EXPECT_ERRNO(snd(s[0], "x", 1, 0), -AX_EPIPE);
    sys_close(s[0]);
}
// AXT-TEST: stream_close_without_unread_data_is_clean_eof
// AXT-COVERS: close,recvfrom,socketpair,write
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(stream_close_without_unread_data_is_clean_eof) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(sys_write(s[1], "u", 1), 1);
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 1);
    sys_close(s[1]);
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 0);   /* no ECONNRESET when nothing was left unread */
    sys_close(s[0]);
}
// AXT-TEST: queue_defaults_report
// AXT-COVERS: close,getsockopt,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(queue_defaults_report) {   /* informational: prints the host defaults for the design note, asserts only sanity */
    int s[2], v = 0, l = 4; struct axt_buf o = { .n = 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_SNDBUF, &v, &l); axt_bputs(&o, "# unix stream SO_SNDBUF="); axt_bputl(&o, v);
    AXT_EXPECT_TRUE(v >= 4096);
    v = 0; l = 4; getsockopt_(s[0], AXS_SOL_SOCKET, AXS_SO_RCVBUF, &v, &l); axt_bputs(&o, " SO_RCVBUF="); axt_bputl(&o, v);
    AXT_EXPECT_TRUE(v >= 4096);
    axt_bflush(&o);
    close2(s);
}
// AXT-TEST: poll_dgram_pair
// AXT-COVERS: close,poll,recvfrom,sendto,shutdown,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(poll_dgram_pair) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN | AX_POLLOUT, 0), AX_POLLOUT);
    AXT_EXPECT_EQ(snd(s[1], "d", 1, 0), 1);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN | AX_POLLOUT, 0), AX_POLLIN | AX_POLLOUT);
    AXT_EXPECT_EQ(rcv(s[0], b, 4, 0), 1);
    AXT_EXPECT_EQ(axt_syscall2(AXS_NR_shutdown, s[1], AXS_SHUT_RDWR), 0);
    AXT_EXPECT_EQ(poll1(s[0], AX_POLLIN, 0) & AX_POLLHUP, 0);   /* peer shutdown(RDWR) on a dgram pair: still no HUP (host). Stream pairs do raise HUP. */
    close2(s);
}
// AXT-TEST: nonblock_via_fcntl_setfl
// AXT-COVERS: close,dup,fcntl,getrlimit,pipe2,read,recvfrom,recvmsg,sendmsg,setrlimit,socketpair
// AXT-ERRNO: read=EAGAIN; recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(nonblock_via_fcntl_setfl) {
    int s[2]; char b[4];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(fcntl_(s[0], 4 /* F_SETFL */, AX_O_NONBLOCK), 0);
    AXT_EXPECT_ERRNO(sys_read(s[0], b, 4), -AX_EAGAIN);
    AXT_EXPECT_TRUE((fcntl_(s[1], AX_F_GETFL, 0) & AX_O_NONBLOCK) == 0);   /* per open file description: the peer is unaffected */
    close2(s);
}
/* (a) receiver's fd table nearly full */
struct axs_rlimit { unsigned long cur, max; };
static long set_nofile(unsigned long cur) { struct axs_rlimit r; axt_syscall2(97, 7, (long)&r); r.cur = cur; return axt_syscall2(160, 7, (long)&r); }
static unsigned long get_nofile(void) { struct axs_rlimit r = { 0, 0 }; axt_syscall2(97, 7, (long)&r); return r.cur; }
static void emfile_case(int type, const char *what) {
    int s[2], p[2], got = -1, fl = -1, rfd[8]; char b[8];
    if (sp(type, 0, s) != 0) { AXT_FAIL("socketpair"); return; }
    if (pipe_(p) != 0) { AXT_FAIL("pipe"); return; }
    int fds[3] = { p[0], p[1], p[0] };
    if (send_fds(s[0], "EM", 2, fds, 3, 0) != 2) { AXT_FAIL("send"); return; }
    unsigned long old = get_nofile();
    long lf = lowest_free();
    AXT_EXPECT_EQ(set_nofile(lf + 1), 0);                         /* exactly ONE free slot */
    long r = recv_fds(s[1], b, 8, rfd, 8, &got, &fl, 0, -1);
    set_nofile(old);
    struct axt_buf o = { .n = 0 };
    axt_bputs(&o, "# EMFILE-probe "); axt_bputs(&o, what); axt_bputs(&o, " recv="); axt_bputl(&o, r);
    axt_bputs(&o, " fds_installed="); axt_bputl(&o, got); axt_bputs(&o, " flags="); axt_bputl(&o, fl); axt_bflush(&o);
    /* host Linux: data IS delivered, as many fds as fit are installed, the rest are closed, MSG_CTRUNC set (the message is consumed) */
    AXT_EXPECT_EQ(r, 2);
    AXT_EXPECT_EQ(got, 1);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 8, 0), -AX_EAGAIN);              /* consumed: not left queued */
    for (int i = 0; i < got; i++) sys_close(rfd[i]);
    close2(p); close2(s);
}
// AXT-TEST: emfile_recv_stream
// AXT-COVERS: close,dup,getrlimit,pipe2,recvfrom,recvmsg,sendmsg,setrlimit,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(emfile_recv_stream) { emfile_case(AXS_SOCK_STREAM, "stream"); }
// AXT-TEST: emfile_recv_dgram
// AXT-COVERS: close,dup,getrlimit,pipe2,recvfrom,recvmsg,sendmsg,setrlimit,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(emfile_recv_dgram) { emfile_case(AXS_SOCK_DGRAM, "dgram"); }
// AXT-TEST: emfile_recv_no_slot_at_all
// AXT-COVERS: close,dup,getrlimit,pipe2,recvfrom,recvmsg,sendmsg,setrlimit,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(emfile_recv_no_slot_at_all) {
    int s[2], p[2], got = -1, fl = -1, rfd[2]; char b[8];
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(pipe_(p), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "N", 1, &p[0], 1, 0), 1);
    unsigned long old = get_nofile();
    long lf = lowest_free();
    AXT_EXPECT_EQ(set_nofile(lf), 0);                              /* ZERO free slots */
    long r = recv_fds(s[1], b, 8, rfd, 2, &got, &fl, 0, -1);
    set_nofile(old);
    struct axt_buf o = { .n = 0 };
    axt_bputs(&o, "# EMFILE-probe zero-slots recv="); axt_bputl(&o, r); axt_bputs(&o, " fds="); axt_bputl(&o, got);
    axt_bputs(&o, " flags="); axt_bputl(&o, fl); axt_bflush(&o);
    /* host: NOT EMFILE. The data is delivered, no fd installed, MSG_CTRUNC set, and the message is consumed (not left queued) */
    AXT_EXPECT_EQ(r, 1);
    AXT_EXPECT_EQ(got, 0);
    AXT_EXPECT_EQ(fl & AXS_MSG_CTRUNC, AXS_MSG_CTRUNC);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 8, 0), -AX_EAGAIN);
    for (int i = 0; i < got; i++) sys_close(rfd[i]);
    close2(p); close2(s);
}
/* (b) deep chain: each socket carries the next one, then everything is closed from the outside */
#define CHAIN 64
// AXT-TEST: scm_deep_chain_closed_from_outside
// AXT-COVERS: close,dup,sendmsg,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_deep_chain_closed_from_outside) {
    int px[CHAIN + 1], py[CHAIN + 1], pr[2];
    long base = lowest_free();
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, pr), 0);
    px[0] = pr[0]; py[0] = pr[1];
    int n = 0;
    for (int i = 1; i <= CHAIN; i++) {
        int q[2];
        if (sp(AXS_SOCK_STREAM, 0, q) != 0) { AXT_FAIL("socketpair in chain"); break; }
        px[i] = q[0]; py[i] = q[1];
        if (send_fds(px[i - 1], "c", 1, &px[i], 1, 0) != 1) { AXT_FAIL("send in chain"); sys_close(px[i]); sys_close(py[i]); break; }
        sys_close(px[i]);                 /* now reachable only through the previous socket's queue */
        n = i;
    }
    AXT_EXPECT_EQ(n, CHAIN);
    for (int i = 0; i <= n; i++) { sys_close(py[i]); }   /* drop the outside references; px[0] last */
    sys_close(px[0]);
    AXT_EXPECT_EQ(lowest_free(), base);   /* no descriptor of ours left behind; kernel releases the nest without hanging */
}
/* (c) cycle */
// AXT-TEST: scm_cycle_close_all
// AXT-COVERS: close,dup,sendmsg,setsockopt,socketpair
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(scm_cycle_close_all) {
    int s[2]; long base = lowest_free();
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_EXPECT_EQ(send_fds(s[0], "1", 1, &s[1], 1, 0), 1);   /* B queued on A's peer, i.e. inside B itself: cycle */
    AXT_EXPECT_EQ(send_fds(s[1], "2", 1, &s[0], 1, 0), 1);
    close2(s);                                                 /* both user fds gone, only in-flight references remain */
    AXT_EXPECT_EQ(lowest_free(), base);
}

/* blocking recv bounded by SO_RCVTIMEO (no alarm, no signal): what a blocking read does after the peer closed / when empty */
#define AXS_SO_RCVTIMEO 20
static long set_rcvtimeo_ms(int fd, long ms) {
    long tv[2] = { ms / 1000, (ms % 1000) * 1000 };
    return axt_syscall5(54 /* setsockopt */, fd, AXS_SOL_SOCKET, AXS_SO_RCVTIMEO, (long)tv, 16);
}
// AXT-TEST: rcvtimeo_blocking_recv_empty_and_after_peer_close
// AXT-COVERS: close,recvfrom,setsockopt,socketpair
// AXT-ERRNO: recvfrom=EAGAIN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(rcvtimeo_blocking_recv_empty_and_after_peer_close) {
    int s[2]; char b[4]; struct axt_buf o = { .n = 0 };
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    AXT_ASSERT_EQ(set_rcvtimeo_ms(s[0], 50), 0);
    long r = axt_syscall6(AXS_NR_recvfrom, s[0], (long)b, 4, 0, 0, 0);   /* BLOCKING recv, empty queue: times out */
    AXT_EXPECT_ERRNO(r, -AX_EAGAIN);
    sys_close(s[1]);
    r = axt_syscall6(AXS_NR_recvfrom, s[0], (long)b, 4, 0, 0, 0);        /* BLOCKING recv after peer close on a dgram pair */
    axt_bputs(&o, "# dgram blocking recv after peer close (SO_RCVTIMEO 50ms) = "); axt_bputl(&o, r); axt_bflush(&o);
    AXT_EXPECT_ERRNO(r, -AX_EAGAIN);                                      /* still times out: a closed dgram peer never wakes the reader */
    sys_close(s[0]);
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    AXT_ASSERT_EQ(set_rcvtimeo_ms(s[0], 50), 0);
    AXT_EXPECT_ERRNO(axt_syscall6(AXS_NR_recvfrom, s[0], (long)b, 4, 0, 0, 0), -AX_EAGAIN);   /* stream, empty */
    sys_close(s[1]);
    AXT_EXPECT_EQ(axt_syscall6(AXS_NR_recvfrom, s[0], (long)b, 4, 0, 0, 0), 0);               /* stream, peer closed: wakes with EOF at once */
    sys_close(s[0]);
}

/* ================= sendto with a destination address on a CONNECTED socketpair (asked by W01, rev 2) ================= */
struct axs_sockaddr_un { unsigned short sun_family; char sun_path[108]; };
static long sendto_a(int fd, const void *addr, long alen) {
    return axt_syscall6(AXS_NR_sendto, fd, (long)"a", 1, AXS_MSG_NOSIGNAL, (long)addr, alen);
}
// AXT-TEST: sendto_addr_on_connected_stream
// AXT-COVERS: recvfrom,sendto
// AXT-ERRNO: recvfrom=EAGAIN; sendto=EFAULT,EINVAL,EISCONN
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sendto_addr_on_connected_stream) {
    int s[2]; char b[4];
    struct axs_sockaddr_un un, inet;
    memset(&un, 0, sizeof un); un.sun_family = AXS_AF_UNIX; un.sun_path[0] = '/'; un.sun_path[1] = 'n';
    memset(&inet, 0, sizeof inet); inet.sun_family = AXS_AF_INET;
    AXT_ASSERT_EQ(sp(AXS_SOCK_STREAM, 0, s), 0);
    /* any non-empty destination on a connected stream socket: EISCONN, nothing queued, whatever the address is */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, sizeof un), -AXS_EISCONN);
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 2), -AXS_EISCONN);       /* AF_UNIX, unnamed length */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &inet, sizeof inet), -AXS_EISCONN);   /* even a wrong family */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 1), -AXS_EISCONN);       /* even a too-short length */
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);             /* none of them queued a byte */
    /* length checks come first / pointer is read: */
    AXT_EXPECT_ERRNO(sendto_a(s[0], (void *)1, sizeof un), -AX_EFAULT);   /* bad address pointer (passed only to the syscall) */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, -1), -AX_EINVAL);        /* negative length */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 4096), -AX_EINVAL);      /* longer than sockaddr_storage (128) */
    /* NULL address, or address with length 0: the address is ignored and the send succeeds */
    AXT_EXPECT_EQ(sendto_a(s[0], 0, 0), 1);
    AXT_EXPECT_EQ(sendto_a(s[0], &un, 0), 1);
    AXT_EXPECT_EQ(sendto_a(s[0], 0, 16), 1);                      /* NULL address with a nonzero length: also ignored */
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 3);
    close2(s);
}
// AXT-TEST: sendto_addr_on_connected_dgram
// AXT-COVERS: recvfrom,sendto
// AXT-ERRNO: recvfrom=EAGAIN; sendto=EFAULT,EINVAL,ENOENT
// AXT-EVIDENCE: HOST-ORACLE
AXT_TEST(sendto_addr_on_connected_dgram) {
    int s[2]; char b[4];
    struct axs_sockaddr_un un, inet;
    memset(&un, 0, sizeof un); un.sun_family = AXS_AF_UNIX; un.sun_path[0] = '/'; un.sun_path[1] = 'n';
    memset(&inet, 0, sizeof inet); inet.sun_family = AXS_AF_INET;
    AXT_ASSERT_EQ(sp(AXS_SOCK_DGRAM, 0, s), 0);
    /* NOT EISCONN: on a datagram socket the address overrides the peer, so it is parsed and looked up */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, sizeof un), -AX_ENOENT);       /* a path that does not exist */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 2), -AX_EINVAL);               /* AF_UNIX but no path (unnamed) */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &inet, sizeof inet), -AX_EINVAL);   /* wrong family */
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 1), -AX_EINVAL);               /* too short to hold a family */
    AXT_EXPECT_ERRNO(sendto_a(s[0], (void *)1, sizeof un), -AX_EFAULT);
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, -1), -AX_EINVAL);
    AXT_EXPECT_ERRNO(sendto_a(s[0], &un, 4096), -AX_EINVAL);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);                   /* nothing queued by the failures */
    /* NULL address or length 0: ignored, goes to the connected peer */
    AXT_EXPECT_EQ(sendto_a(s[0], 0, 0), 1);
    AXT_EXPECT_EQ(sendto_a(s[0], &un, 0), 1);
    AXT_EXPECT_EQ(sendto_a(s[0], 0, 16), 1);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    AXT_EXPECT_EQ(rcv(s[1], b, 4, 0), 1);
    AXT_EXPECT_ERRNO(rcv(s[1], b, 4, 0), -AX_EAGAIN);
    close2(s);
}
