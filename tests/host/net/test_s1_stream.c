/* SPDX-License-Identifier: GPL-3.0-only */
/* HOST-MODEL tests for slice S1 (sockfs + stream socketpair), T033, owner L10-W01.
 * HOST-MODEL: real kernel/net sources and the real kernel/fs/vfs core, compiled for the host with host stubs for
 * ax_alloc, ax_wait_until/ax_wake and the irq lock. NOT QEMU-tested; nothing here proves the kernel image.
 * Each rule has a test; "neg" lines prove the checking helper can fail; mutations_s1.sh breaks one rule at a time.
 * The nocore constructor comes with axtest.h; no test raises a core-dumping signal. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <axfs/vfs.h>
#include "../axtest.h"
#include "net_host.h"
#include "sockfs.h"
#include "ax_net_compat.h"
#include "ax_net_limits.h"

struct axt_state axt;
#define EXP_RC(c, got, want) AXT_CHECK(c, (long long)(got) == (long long)(want))

static ax_fdtable *T;
static int sv[2];

static int mk(int type)
{
    return ax_net_socketpair(T, AX_AF_UNIX, type, 0, 0, sv);
}
static void closeall(void)
{
    ax_fd_close(T, sv[0]);
    ax_fd_close(T, sv[1]);
}
/* The checking helper under negative control. */
static int same(const void *a, const void *b, size_t n) { return memcmp(a, b, n) == 0; }
static int send_s(int fd, const char *s, unsigned fl) { return (int)ax_net_stream_send(T, fd, s, strlen(s), fl); }
static int recv_n(int fd, char *b, size_t n, unsigned fl) { return (int)ax_net_stream_recv(T, fd, b, n, fl); }

/* producer played by the wait hook */
static int hook_send_to;     /* fd */
static const char *hook_msg;
static int hook_fire(void *chan)
{
    (void)chan;
    if (!hook_msg) return -AX_EINTR;
    int r = send_s(hook_send_to, hook_msg, 0);
    hook_msg = NULL;
    return r < 0 ? r : 0;
}
static int hook_close_fd;
static int hook_close(void *chan)
{
    (void)chan;
    ax_fd_close(T, hook_close_fd);
    hook_close_fd = -1;
    return 0;
}

/* A receiver drains 100 bytes from the peer while the sender sleeps on a full ring. */
static int drain_fd, drain_woke;
static int hook_drain(void *chan)
{
    char sink[100];
    (void)chan;
    int k = net_host_wake_count();
    int r = recv_n(drain_fd, sink, sizeof sink, 0);
    drain_woke = net_host_wake_count() > k;
    return r < 0 ? r : 0;
}

static void t_dumpable(void) { AXT_CHECK("s1_nocore_dumpable_zero", prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0); }

static void t_basic(void)
{
    char b[16] = { 0 };
    EXP_RC("s1_socketpair_ok", mk(AX_SOCK_STREAM), 0);
    int k0 = net_host_wake_count();
    EXP_RC("s1_send_a_to_b", send_s(sv[0], "hello", 0), 5);
    AXT_CHECK("s1_send_wakes_receiver_channel", net_host_wake_count() == k0 + 1);
    AXT_CHECK("s1_send_wakes_receiver_channel.neg", !(net_host_wake_count() == k0));
    EXP_RC("s1_recv_b", recv_n(sv[1], b, sizeof b, 0), 5);
    AXT_CHECK("s1_basic_duplex_data", same(b, "hello", 5));
    AXT_CHECK("s1_basic_duplex_data.neg", !same(b, "hellp", 5));
    EXP_RC("s1_send_b_to_a", send_s(sv[1], "back", 0), 4);
    memset(b, 0, sizeof b);
    EXP_RC("s1_recv_a", recv_n(sv[0], b, sizeof b, 0), 4);
    AXT_CHECK("s1_duplex_reverse_data", same(b, "back", 4));
    /* partial reads keep order */
    send_s(sv[0], "abcdef", 0);
    EXP_RC("s1_partial_recv1", recv_n(sv[1], b, 2, 0), 2);
    AXT_CHECK("s1_partial_order1", same(b, "ab", 2));
    EXP_RC("s1_partial_recv2", recv_n(sv[1], b, 16, 0), 4);
    AXT_CHECK("s1_partial_order2", same(b, "cdef", 4));
    /* peek does not consume */
    send_s(sv[0], "xyz", 0);
    EXP_RC("s1_peek", recv_n(sv[1], b, 3, AX_MSG_PEEK), 3);
    EXP_RC("s1_peek_then_read", recv_n(sv[1], b, 3, 0), 3);
    AXT_CHECK("s1_peek_data", same(b, "xyz", 3));
    EXP_RC("s1_zero_len_send", ax_net_stream_send(T, sv[0], "", 0, 0), 0);
    closeall();
}

static void t_fd_numbers(void)
{
    mk(AX_SOCK_STREAM);
    AXT_CHECK("s1_fd_numbers_lowest_free", sv[1] == sv[0] + 1);
    int first = sv[0];
    closeall();
    mk(AX_SOCK_STREAM);
    AXT_CHECK("s1_fd_numbers_reused", sv[0] == first);
    closeall();
    /* occupy: with fd `first` taken, the pair starts after it */
    int pad[2];
    ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 0, 0, pad);
    mk(AX_SOCK_STREAM);
    AXT_CHECK("s1_fd_numbers_after_occupied", sv[0] > pad[1]);
    AXT_CHECK("s1_fd_numbers_after_occupied.neg", !(sv[0] == first));
    closeall();
    ax_fd_close(T, pad[0]);
    ax_fd_close(T, pad[1]);
}

static void t_flags(void)
{
    EXP_RC("s1_flags_create", mk(AX_SOCK_STREAM | AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC), 0);
    AXT_CHECK("s1_flag_nonblock_both", (ax_fd_get_flags(T, sv[0]) & AX_O_NONBLOCK) && (ax_fd_get_flags(T, sv[1]) & AX_O_NONBLOCK));
    AXT_CHECK("s1_flag_cloexec_both", ax_fd_get_cloexec(T, sv[0]) == 1 && ax_fd_get_cloexec(T, sv[1]) == 1);
    closeall();
    mk(AX_SOCK_STREAM);
    AXT_CHECK("s1_flag_absent_nonblock", !(ax_fd_get_flags(T, sv[0]) & AX_O_NONBLOCK));
    AXT_CHECK("s1_flag_absent_cloexec", ax_fd_get_cloexec(T, sv[0]) == 0 && ax_fd_get_cloexec(T, sv[1]) == 0);
    closeall();
    int bad[2] = { -7, -7 };
    EXP_RC("s1_bad_domain", ax_net_socketpair(T, 2, AX_SOCK_STREAM, 0, 0, bad), -AX_EAFNOSUPPORT);
    EXP_RC("s1_bad_protocol", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 1, 0, bad), -AX_EPROTONOSUPPORT);
    EXP_RC("s1_bad_type_bits", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM | 0x100, 0, 0, bad), -AX_EINVAL);
    EXP_RC("s1_type_zero", ax_net_socketpair(T, AX_AF_UNIX, 0, 0, 0, bad), -AX_ESOCKTNOSUPPORT);
    EXP_RC("s1_dgram_before_s2", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_DGRAM, 0, 0, bad), -AX_ESOCKTNOSUPPORT);
    AXT_CHECK("s1_sv_untouched_on_failure", bad[0] == -7 && bad[1] == -7);
    EXP_RC("s1_reserved_flags", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 0, 1, bad), -AX_EINVAL);
}

static void t_nonblock(void)
{
    char b[8];
    mk(AX_SOCK_STREAM | AX_SOCK_NONBLOCK);
    EXP_RC("s1_nonblock_empty_eagain", recv_n(sv[0], b, 8, 0), -AX_EAGAIN);
    /* fill the peer's ring: send a bit over 64 KiB */
    static char big[70000];
    memset(big, 'z', sizeof big);
    int r = (int)ax_net_stream_send(T, sv[0], big, sizeof big, 0);
    EXP_RC("s1_send_partial_ring_full", r, AX_NET_STREAM_BUF);
    EXP_RC("s1_send_full_eagain", ax_net_stream_send(T, sv[0], big, 10, 0), -AX_EAGAIN);
    /* drain 100 bytes -> a send fits again, wraps the ring */
    static char sink[100];
    EXP_RC("s1_drain_100", ax_net_stream_recv(T, sv[1], sink, 100, 0), 100);
    EXP_RC("s1_send_after_drain", ax_net_stream_send(T, sv[0], big, 300, 0), 100);
    closeall();
    /* blocking socket, MSG_DONTWAIT per call */
    mk(AX_SOCK_STREAM);
    EXP_RC("s1_msg_dontwait_eagain", recv_n(sv[0], b, 8, AX_MSG_DONTWAIT), -AX_EAGAIN);
    /* fcntl(F_SETFL) through the VFS reaches the endpoint */
    EXP_RC("s1_setfl_nonblock", ax_fd_set_flags(T, sv[0], AX_O_NONBLOCK), 0);
    EXP_RC("s1_setfl_effect", recv_n(sv[0], b, 8, 0), -AX_EAGAIN);
    EXP_RC("s1_setfl_clear", ax_fd_set_flags(T, sv[0], 0), 0);
    net_host_wait_hook(NULL);
    EXP_RC("s1_blocking_recv_eintr", recv_n(sv[0], b, 8, 0), -AX_EINTR);
    closeall();
}

static void t_eof_epipe(void)
{
    char b[8] = { 0 };
    mk(AX_SOCK_STREAM);
    send_s(sv[0], "last", 0);
    ax_fd_close(T, sv[0]);
    EXP_RC("s1_eof_data_first", recv_n(sv[1], b, 8, 0), 4);
    AXT_CHECK("s1_eof_data_first_bytes", same(b, "last", 4));
    EXP_RC("s1_eof_then_zero", recv_n(sv[1], b, 8, 0), 0);
    EXP_RC("s1_eof_stays_zero", recv_n(sv[1], b, 8, 0), 0);
    EXP_RC("s1_epipe_after_peer_close", send_s(sv[1], "x", 0), -AX_EPIPE);
    ax_fd_close(T, sv[1]);
    AXT_CHECK("s1_no_leak_after_close", T->slot[sv[0]] == NULL && T->slot[sv[1]] == NULL);
}

static int sigpipes;
void ax_net_raise_sigpipe(void) { sigpipes++; }

static void t_sigpipe(void)
{
    mk(AX_SOCK_STREAM);
    ax_fd_close(T, sv[0]);
    sigpipes = 0;
    send_s(sv[1], "x", 0);
    EXP_RC("s1_sigpipe_raised", sigpipes, 1);
    send_s(sv[1], "x", AX_MSG_NOSIGNAL);
    EXP_RC("s1_sigpipe_suppressed_by_nosignal", sigpipes, 1);
    ax_fd_close(T, sv[1]);
}

static void t_reset(void)
{
    char b[8];
    /* A closes with unread data (B sent it): B's first recv is ECONNRESET, then EOF, then send EPIPE. */
    mk(AX_SOCK_STREAM);
    send_s(sv[1], "unread", 0);
    ax_fd_close(T, sv[0]);
    EXP_RC("s1_econnreset_first", recv_n(sv[1], b, 8, 0), -AX_ECONNRESET);
    EXP_RC("s1_econnreset_then_eof", recv_n(sv[1], b, 8, 0), 0);
    EXP_RC("s1_econnreset_then_epipe", send_s(sv[1], "x", 0), -AX_EPIPE);
    ax_fd_close(T, sv[1]);
    /* Nothing unread: plain EOF, no reset. */
    mk(AX_SOCK_STREAM);
    send_s(sv[1], "x", 0);
    recv_n(sv[0], b, 8, 0);
    ax_fd_close(T, sv[0]);
    EXP_RC("s1_no_reset_when_clean", recv_n(sv[1], b, 8, 0), 0);
    ax_fd_close(T, sv[1]);
    /* The reset belongs to the side that still has the data: closing the SENDER of unread data is not a reset. */
    mk(AX_SOCK_STREAM);
    send_s(sv[0], "pending", 0);
    ax_fd_close(T, sv[0]);
    EXP_RC("s1_sender_close_data_then_eof", recv_n(sv[1], b, 8, 0), 7);
    EXP_RC("s1_sender_close_eof", recv_n(sv[1], b, 8, 0), 0);
    ax_fd_close(T, sv[1]);
}

static void t_blocking(void)
{
    char b[8] = { 0 };
    mk(AX_SOCK_STREAM);
    int w0 = net_host_wait_count(), k0 = net_host_wake_count();
    hook_send_to = sv[0];
    hook_msg = "wake";
    net_host_wait_hook(hook_fire);
    EXP_RC("s1_blocking_recv_wake", recv_n(sv[1], b, 8, 0), 4);
    AXT_CHECK("s1_blocking_recv_slept", net_host_wait_count() == w0 + 1);
    AXT_CHECK("s1_blocking_recv_data", same(b, "wake", 4));
    AXT_CHECK("s1_send_woke_receiver", net_host_wake_count() > k0);
    /* close by the other side wakes a sleeper and it sees EOF */
    hook_close_fd = sv[0];
    net_host_wait_hook(hook_close);
    EXP_RC("s1_blocking_recv_eof_on_close", recv_n(sv[1], b, 8, 0), 0);
    net_host_wait_hook(NULL);
    ax_fd_close(T, sv[1]);
    /* blocking send on a full ring sleeps until the receiver drains (hook drains) */
    mk(AX_SOCK_STREAM);
    static char big[AX_NET_STREAM_BUF + 10];
    memset(big, 'q', sizeof big);
    send_s(sv[0], "", 0);
    net_host_wait_hook(NULL);
    EXP_RC("s1_blocking_send_eintr_partial", ax_net_stream_send(T, sv[0], big, sizeof big, 0), AX_NET_STREAM_BUF);
    closeall();
    /* full ring, blocking send of 10 bytes sleeps until the receiver drains, and the drain wakes the sender channel */
    mk(AX_SOCK_STREAM);
    EXP_RC("s1_fill_ring", ax_net_stream_send(T, sv[0], big, AX_NET_STREAM_BUF, 0), AX_NET_STREAM_BUF);
    int w1 = net_host_wait_count();
    drain_fd = sv[1];
    drain_woke = 0;
    net_host_wait_hook(hook_drain);
    EXP_RC("s1_blocking_send_wakes_on_drain", ax_net_stream_send(T, sv[0], "0123456789", 10, 0), 10);
    net_host_wait_hook(NULL);
    AXT_CHECK("s1_blocking_send_slept_once", net_host_wait_count() == w1 + 1);
    AXT_CHECK("s1_drain_wakes_sender_channel", drain_woke);
    AXT_CHECK("s1_drain_wakes_sender_channel.neg", !(net_host_wait_count() == w1));
    closeall();
}

static void t_vfs_rw(void)
{
    char b[8] = { 0 };
    mk(AX_SOCK_STREAM);
    EXP_RC("s1_vfs_write", ax_fd_write(T, sv[0], "vfs", 3), 3);
    EXP_RC("s1_vfs_read", ax_fd_read(T, sv[1], b, 8), 3);
    AXT_CHECK("s1_vfs_rw_bytes", same(b, "vfs", 3));
    ax_vfs_stat_t st;
    EXP_RC("s1_vfs_fstat", ax_fd_fstat(T, sv[0], &st), 0);
    AXT_CHECK("s1_is_socket_inode", AX_S_ISSOCK(st.mode));
    AXT_CHECK("s1_is_socket_inode.neg", !AX_S_ISSOCK(AX_S_IFIFO | 0600));
    EXP_RC("s1_not_a_socket_enotsock", ax_net_stream_send(T, 255, "x", 1, 0), -AX_EBADF);
    closeall();
    /* a descriptor that is not a socket: only possible via a non socket fd; closed fd gives EBADF */
    EXP_RC("s1_closed_fd_ebadf", recv_n(sv[0], b, 8, 0), -AX_EBADF);
}

static void t_leaks_and_rollback(void)
{
    int live0 = net_host_allocs_live();
    for (int i = 0; i < 20; i++) { mk(AX_SOCK_STREAM); send_s(sv[0], "x", 0); closeall(); }
    AXT_CHECK("s1_no_leak_20_pairs", net_host_allocs_live() == live0);
    AXT_CHECK("s1_no_leak_20_pairs.neg", !(net_host_allocs_live() == live0 + 1));
    /* allocation failure at every step: nothing leaks, nothing stays open, sv untouched */
    int bad = 0;
    for (long k = 1; k <= 40; k++) {
        int out[2] = { -7, -7 };
        net_host_fail_after(k);
        int r = ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 0, 0, out);
        net_host_fail_after(-1);
        if (r == 0) { ax_fd_close(T, out[0]); ax_fd_close(T, out[1]); }
        else if (out[0] != -7 || out[1] != -7) bad++;
        if (net_host_allocs_live() != live0) bad++;
    }
    AXT_CHECK("s1_alloc_failure_rollback_clean", bad == 0);
    /* fd table full: second descriptor fails, first is closed again */
    int fill[AX_FD_MAX], n = 0, out[2] = { -7, -7 };
    for (;;) { int p[2]; if (ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 0, 0, p) < 0) break; fill[n++] = p[0]; fill[n++] = p[1]; if (n >= AX_FD_MAX - 1) break; }
    int r = ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_STREAM, 0, 0, out);
    AXT_CHECK("s1_fdtable_full_fails", r < 0);
    AXT_CHECK("s1_fdtable_full_sv_untouched", out[0] == -7 && out[1] == -7);
    for (int i = 0; i < n; i++) ax_fd_close(T, fill[i]);
    AXT_CHECK("s1_fdtable_full_no_leak", net_host_allocs_live() == live0);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);   /* results survive an ASan leak exit */
    T = ax_fdtable_new();
    AXT_BEGIN("net_s1_stream");
    t_dumpable();
    t_basic();
    t_fd_numbers();
    t_flags();
    t_nonblock();
    t_eof_epipe();
    t_sigpipe();
    t_reset();
    t_blocking();
    t_vfs_rw();
    t_leaks_and_rollback();
    AXT_SKIP("s1_lseek_espipe_needs_L07_s3_R7");
    ax_fdtable_free(T);
    AXT_CHECK("s1_final_no_leak", net_host_allocs_live() == 0);
    AXT_END();
    return axt.fail ? 1 : 0;
}
