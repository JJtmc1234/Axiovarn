/* SPDX-License-Identifier: GPL-3.0-only */
/* HOST-MODEL tests for slice S2 (AF_UNIX SOCK_DGRAM socketpair), T033, owner L10-W03.
 * HOST-MODEL: the real kernel/net sources (sockfs.c, sock_stream.c, sock_dgram.c) and the real kernel/fs/vfs core, built for
 * the host with host stubs for ax_alloc, ax_wait_until/ax_wake and the irq lock. NOT QEMU-tested: nothing here proves the
 * kernel image, blocking with a real scheduler, or SMP. Blocking is modelled: ax_wait_until runs a hook that plays "the other
 * thread" (design 7.1).
 * Each rule has a check; a ".neg" check proves the assertion style can fail (same helper, wrong expectation);
 * mutations_s2.sh breaks one rule at a time in a private copy and the suite must then fail BY A CHECK.
 * Linux behaviour mirrored (HOST-ORACLE, docs/SOCKET-COMPAT-TESTS.md section 4): probes dgram_boundaries, dgram_truncation,
 * dgram_empty_message, dgram_emsgsize, dgram_queue_full_eagain_order, dgram_peer_close; our limits are 16 messages / 65536 bytes
 * (DEVIATION, design 10). Safety: axtest.h pulls in nocore.h (non-dumpable before main); no test raises SEGV/ABRT/BUS/FPE/ILL;
 * no bad pointer is ever dereferenced; scratch is none (everything is in memory). */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <axfs/vfs.h>
#include "../axtest.h"
#include "net_host.h"
#include "sockfs.h"
#include "sock_internal.h"
#include "ax_net_compat.h"
#include "ax_net_limits.h"

struct axt_state axt;
#define EXP_RC(c, got, want) AXT_CHECK(c, (long long)(got) == (long long)(want))

static ax_fdtable *T;
static char gbig[AX_NET_DGRAM_MAX_BYTES + 8];   /* a real buffer for every oversize send: a bug can never read past it */
static int sv[2];

/* SIGPIPE model: the real hook is weak in sockfs.c; this strong one only counts. Datagrams must never call it. */
static int sigpipes;
void ax_net_raise_sigpipe(void) { sigpipes++; }

static int mk(int type) { return ax_net_socketpair(T, AX_AF_UNIX, type, 0, 0, sv); }
static void closeall(void) { ax_fd_close(T, sv[0]); ax_fd_close(T, sv[1]); }
static int same(const void *a, const void *b, size_t n) { return memcmp(a, b, n) == 0; }
static int ds(int fd, const void *p, size_t n, unsigned fl) { return (int)ax_net_stream_send(T, fd, p, n, fl); }
static int dr(int fd, void *b, size_t n, unsigned fl) { return (int)ax_net_stream_recv(T, fd, b, n, fl); }
/* recv through the slot S3 will use (recv_flags), so the truncation flag is observable */
static int drf(int fd, void *b, size_t n, unsigned fl, unsigned *of)
{
    struct ax_sock *s;
    if (ax_sock_of_fd(T, fd, &s) < 0) return -AX_EBADF;
    return (int)s->tops->recv_flags(s, b, n, fl, of);
}
static int nbpair(void) { return mk(AX_SOCK_DGRAM | AX_SOCK_NONBLOCK); }

static void t_dumpable(void) { AXT_CHECK("s2_nocore_dumpable_zero", prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0); }

/* ---- creation: proves the strong ops overrode S1's weak default ---- */
static void t_create(void)
{
    struct ax_sock *s;
    int out[2] = { -7, -7 };
    EXP_RC("s2_socketpair_dgram_ok", mk(AX_SOCK_DGRAM), 0);
    AXT_CHECK("s2_fds_adjacent_lowest", sv[1] == sv[0] + 1);
    AXT_CHECK("s2_endpoint_type_is_dgram", ax_sock_of_fd(T, sv[0], &s) == 0 && s->type == AX_SOCK_DGRAM);
    AXT_CHECK("s2_endpoint_type_is_dgram.neg", !(ax_sock_of_fd(T, sv[0], &s) == 0 && s->type == AX_SOCK_STREAM));
    AXT_CHECK("s2_dgram_ops_are_strong", s->tops == &ax_sock_dgram_ops && s->tops->recv_flags != NULL && s->tops->recv != NULL);
    closeall();
    EXP_RC("s2_seqpacket_still_rejected", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_SEQPACKET, 0, 0, out), -AX_ESOCKTNOSUPPORT);
    AXT_CHECK("s2_seqpacket_sv_untouched", out[0] == -7 && out[1] == -7);
    EXP_RC("s2_dgram_protocol_nonzero", ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_DGRAM, 5, 0, out), -AX_EPROTONOSUPPORT);
    EXP_RC("s2_dgram_nonblock_flag", nbpair(), 0);
    AXT_CHECK("s2_dgram_nonblock_both", ax_sock_of_fd(T, sv[0], &s) == 0 && s->nonblock == 1 && ax_sock_of_fd(T, sv[1], &s) == 0 && s->nonblock == 1);
    closeall();
}

/* ---- boundaries, order, duplex (probe dgram_boundaries, sp_dgram_basic) ---- */
static void t_boundaries(void)
{
    char b[32];
    nbpair();
    EXP_RC("s2_send_3", ds(sv[0], "aaa", 3, 0), 3);
    EXP_RC("s2_send_2", ds(sv[0], "bb", 2, 0), 2);
    EXP_RC("s2_send_1", ds(sv[0], "c", 1, 0), 1);
    memset(b, 0, sizeof b);
    EXP_RC("s2_recv_first_is_3_not_merged", dr(sv[1], b, sizeof b, 0), 3);
    AXT_CHECK("s2_recv_first_bytes", same(b, "aaa", 3));
    AXT_CHECK("s2_recv_first_bytes.neg", !same(b, "aab", 3));
    EXP_RC("s2_recv_second_is_2", dr(sv[1], b, sizeof b, 0), 2);
    AXT_CHECK("s2_recv_second_bytes_fifo", same(b, "bb", 2));
    EXP_RC("s2_recv_third_is_1", dr(sv[1], b, sizeof b, 0), 1);
    AXT_CHECK("s2_recv_third_bytes_fifo", b[0] == 'c');
    EXP_RC("s2_recv_empty_eagain", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    EXP_RC("s2_recv_empty_eagain.neg_is_not_zero", dr(sv[1], b, sizeof b, 0) == 0, 0);   /* EAGAIN, never EOF */
    /* duplex: the other direction has its own queue */
    EXP_RC("s2_reverse_send", ds(sv[1], "back", 4, 0), 4);
    EXP_RC("s2_reverse_recv_other_queue_empty", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    EXP_RC("s2_reverse_recv", dr(sv[0], b, sizeof b, 0), 4);
    AXT_CHECK("s2_reverse_bytes", same(b, "back", 4));
    /* the VFS read/write path is the same queue: one message per read */
    EXP_RC("s2_vfs_write_1", ax_fd_write(T, sv[0], "xy", 2), 2);
    EXP_RC("s2_vfs_write_2", ax_fd_write(T, sv[0], "z", 1), 1);
    EXP_RC("s2_vfs_read_one_message", ax_fd_read(T, sv[1], b, sizeof b), 2);
    EXP_RC("s2_vfs_read_next_message", ax_fd_read(T, sv[1], b, sizeof b), 1);
    closeall();
}

/* ---- wake order: receiver is woken after enqueue, sender after dequeue ---- */
static void t_wakes(void)
{
    char b[8];
    nbpair();
    int k0 = net_host_wake_count();
    ds(sv[0], "w", 1, 0);
    AXT_CHECK("s2_send_wakes_receiver", net_host_wake_count() == k0 + 1);
    AXT_CHECK("s2_send_wakes_receiver.neg", !(net_host_wake_count() == k0));
    k0 = net_host_wake_count();
    dr(sv[1], b, sizeof b, 0);
    AXT_CHECK("s2_recv_wakes_sender", net_host_wake_count() == k0 + 1);
    AXT_CHECK("s2_recv_wakes_sender.neg", !(net_host_wake_count() == k0));
    k0 = net_host_wake_count();
    dr(sv[1], b, sizeof b, 0);              /* EAGAIN: nothing changed, nothing to wake */
    AXT_CHECK("s2_empty_recv_wakes_nobody", net_host_wake_count() == k0);
    closeall();
}

/* ---- zero-length datagram (probe dgram_empty_message) ---- */
static void t_zero_len(void)
{
    char b[8];
    unsigned of = 77;
    nbpair();
    EXP_RC("s2_zero_len_send_ok", ds(sv[0], "", 0, 0), 0);
    EXP_RC("s2_zero_len_recv_returns_0", dr(sv[1], b, sizeof b, 0), 0);
    EXP_RC("s2_zero_len_consumed_next_eagain", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    /* a zero-length datagram occupies one slot and no bytes */
    int ok = 0;
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ok += ds(sv[0], "", 0, 0) == 0;
    EXP_RC("s2_zero_len_fills_all_slots", ok, AX_NET_DGRAM_MAX_MSGS);
    EXP_RC("s2_zero_len_slot_limit_eagain", ds(sv[0], "", 0, 0), -AX_EAGAIN);
    EXP_RC("s2_zero_len_slot_limit_eagain.neg_one_more_accepted", ds(sv[0], "", 0, 0) == 0, 0);
    EXP_RC("s2_zero_len_drain_one", drf(sv[1], b, sizeof b, 0, &of), 0);
    AXT_CHECK("s2_zero_len_no_trunc_flag", of == 0);
    EXP_RC("s2_zero_len_slot_reusable", ds(sv[0], "", 0, 0), 0);
    closeall();
    /* recv with a zero-length BUFFER consumes a non-empty datagram, reports TRUNC (probe dgram_peek_trunc family) */
    nbpair();
    ds(sv[0], "abc", 3, 0);
    of = 0;
    EXP_RC("s2_n0_recv_returns_0", drf(sv[1], b, 0, 0, &of), 0);
    AXT_CHECK("s2_n0_recv_reports_trunc", of == AX_MSG_TRUNC);
    EXP_RC("s2_n0_recv_consumed", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    closeall();
}

/* ---- truncation (probe dgram_truncation) ---- */
static void t_trunc(void)
{
    char b[16];
    unsigned of = 0xdead;
    nbpair();
    ds(sv[0], "0123456789", 10, 0);
    memset(b, 'x', sizeof b);
    EXP_RC("s2_trunc_returns_copied_len", drf(sv[1], b, 4, 0, &of), 4);
    AXT_CHECK("s2_trunc_flag_set_and_overwrites_garbage", of == AX_MSG_TRUNC);
    AXT_CHECK("s2_trunc_flag_set.neg", !(of == 0));
    AXT_CHECK("s2_trunc_bytes", same(b, "0123", 4) && b[4] == 'x');
    EXP_RC("s2_trunc_rest_discarded", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    ds(sv[0], "abcd", 4, 0);
    of = 0xdead;
    EXP_RC("s2_exact_fit_len", drf(sv[1], b, 4, 0, &of), 4);
    AXT_CHECK("s2_exact_fit_no_flag", of == 0);
    ds(sv[0], "abcd", 4, 0);
    of = 0xdead;
    EXP_RC("s2_big_buffer_len", drf(sv[1], b, sizeof b, 0, &of), 4);
    AXT_CHECK("s2_big_buffer_no_flag", of == 0);
    /* the plain recv slot (no flags out) truncates the same way */
    ds(sv[0], "0123456789", 10, 0);
    EXP_RC("s2_plain_recv_truncates", dr(sv[1], b, 3, 0), 3);
    EXP_RC("s2_plain_recv_truncated_consumed", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    closeall();
}

/* ---- MSG_PEEK: stays queued, truncation still reported ---- */
static void t_peek(void)
{
    char b[16];
    unsigned of = 0;
    nbpair();
    ds(sv[0], "hello", 5, 0);
    EXP_RC("s2_peek_returns_len", drf(sv[1], b, sizeof b, AX_MSG_PEEK, &of), 5);
    AXT_CHECK("s2_peek_bytes", same(b, "hello", 5));
    EXP_RC("s2_peek_does_not_consume", drf(sv[1], b, sizeof b, AX_MSG_PEEK, &of), 5);
    of = 0;
    EXP_RC("s2_peek_short_buffer", drf(sv[1], b, 2, AX_MSG_PEEK, &of), 2);
    AXT_CHECK("s2_peek_reports_trunc", of == AX_MSG_TRUNC);
    EXP_RC("s2_peek_then_real_recv", dr(sv[1], b, sizeof b, 0), 5);
    EXP_RC("s2_peek_consumed_after_real_recv", dr(sv[1], b, sizeof b, AX_MSG_PEEK), -AX_EAGAIN);
    /* peek must not give the sender its slot back */
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ds(sv[0], "p", 1, 0);
    drf(sv[1], b, sizeof b, AX_MSG_PEEK, &of);
    EXP_RC("s2_peek_keeps_queue_full", ds(sv[0], "p", 1, 0), -AX_EAGAIN);
    closeall();
}

/* ---- queue limits: 16 messages (probe dgram_queue_full_eagain_order), 65536 bytes, EMSGSIZE (dgram_emsgsize) ---- */
static void t_limits(void)
{
    char b[8], one = 0;
    static char big[AX_NET_DGRAM_MAX_BYTES + 2];
    int ok = 0, fifo = 1;
    nbpair();
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) { char c = (char)('A' + i); ok += ds(sv[0], &c, 1, 0) == 1; }
    EXP_RC("s2_queue_accepts_exactly_16", ok, AX_NET_DGRAM_MAX_MSGS);
    EXP_RC("s2_queue_17th_is_eagain", ds(sv[0], "Q", 1, 0), -AX_EAGAIN);
    EXP_RC("s2_queue_17th_is_eagain.neg_not_accepted", ds(sv[0], "Q", 1, 0) == 1, 0);
    EXP_RC("s2_reverse_queue_independent", ds(sv[1], "r", 1, 0), 1);
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) { if (dr(sv[1], &one, 1, 0) != 1 || one != 'A' + i) fifo = 0; if (i == 0) EXP_RC("s2_queue_writable_after_one_recv", ds(sv[0], "N", 1, 0), 1); }
    AXT_CHECK("s2_queue_fifo_order_kept", fifo);
    EXP_RC("s2_queue_late_message_after_drain", dr(sv[1], &one, 1, 0), 1);
    AXT_CHECK("s2_queue_late_message_bytes", one == 'N');
    EXP_RC("s2_queue_empty_again", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    closeall();
    /* the byte limit and EMSGSIZE */
    nbpair();
    memset(big, 'z', sizeof big);
    EXP_RC("s2_emsgsize_65537", ds(sv[0], big, AX_NET_DGRAM_MAX_BYTES + 1, 0), -AX_EMSGSIZE);
    EXP_RC("s2_emsgsize_nothing_queued", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    EXP_RC("s2_emsgsize_huge", ds(sv[0], big, AX_NET_DGRAM_MAX_BYTES + 2, 0), -AX_EMSGSIZE);
    EXP_RC("s2_max_message_65536_accepted", ds(sv[0], big, AX_NET_DGRAM_MAX_BYTES, 0), AX_NET_DGRAM_MAX_BYTES);
    EXP_RC("s2_bytes_full_one_byte_eagain", ds(sv[0], "x", 1, 0), -AX_EAGAIN);
    EXP_RC("s2_bytes_full_zero_len_still_fits", ds(sv[0], "", 0, 0), 0);
    EXP_RC("s2_bytes_full_recv_len", dr(sv[1], big, sizeof big, 0), AX_NET_DGRAM_MAX_BYTES);
    EXP_RC("s2_bytes_full_zero_len_recv", dr(sv[1], big, sizeof big, 0), 0);
    EXP_RC("s2_bytes_released_by_recv", ds(sv[0], big, AX_NET_DGRAM_MAX_BYTES, 0), AX_NET_DGRAM_MAX_BYTES);
    dr(sv[1], big, sizeof big, 0);
    /* 3 x 20000 bytes: the third does not fit, nothing partial is queued */
    ds(sv[0], big, 20000, 0); ds(sv[0], big, 20000, 0); ds(sv[0], big, 20000, 0);
    EXP_RC("s2_all_or_nothing_4th_20000", ds(sv[0], big, 20000, 0), -AX_EAGAIN);
    EXP_RC("s2_all_or_nothing_small_still_fits", ds(sv[0], big, 5536, 0), 5536);
    int n = 0, whole = 1;
    for (;;) { int r = dr(sv[1], big, sizeof big, 0); if (r < 0) break; n++; if (r != 20000 && r != 5536) whole = 0; }
    EXP_RC("s2_all_or_nothing_four_messages", n, 4);
    AXT_CHECK("s2_all_or_nothing_no_partial_message", whole);
    closeall();
}

/* ---- peer close (probe dgram_peer_close) ---- */
static void t_peer_close(void)
{
    char b[16];
    nbpair();
    ds(sv[0], "one", 3, 0);
    ds(sv[0], "two", 3, 0);
    ax_fd_close(T, sv[0]);
    int s0 = sigpipes;
    EXP_RC("s2_closed_peer_queued_first", dr(sv[1], b, sizeof b, 0), 3);
    AXT_CHECK("s2_closed_peer_queued_first_bytes", same(b, "one", 3));
    EXP_RC("s2_closed_peer_queued_second", dr(sv[1], b, sizeof b, 0), 3);
    EXP_RC("s2_closed_peer_then_eagain", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    EXP_RC("s2_closed_peer_then_eagain.neg_not_eof", dr(sv[1], b, sizeof b, 0) == 0, 0);
    EXP_RC("s2_send_to_closed_peer_econnrefused", ds(sv[1], "x", 1, 0), -AX_ECONNREFUSED);
    EXP_RC("s2_send_to_closed_peer_not_epipe", ds(sv[1], "x", 1, 0) == -AX_EPIPE, 0);
    AXT_CHECK("s2_send_to_closed_peer_no_sigpipe", sigpipes == s0);
    AXT_CHECK("s2_send_to_closed_peer_no_sigpipe.neg", !(sigpipes == s0 + 1));
    EXP_RC("s2_send_to_closed_peer_zero_len", ds(sv[1], "", 0, 0), -AX_ECONNREFUSED);
    ax_fd_close(T, sv[1]);
    /* closing with unread messages: no reset error for datagrams, nothing leaks (checked in t_leaks) */
    nbpair();
    ds(sv[1], "unread", 6, 0);                  /* queued in sv[0]'s receive queue */
    ax_fd_close(T, sv[0]);                      /* the receiver goes away with a message unread */
    EXP_RC("s2_sender_after_receiver_close_unread", ds(sv[1], "x", 1, 0), -AX_ECONNREFUSED);
    EXP_RC("s2_no_econnreset_for_dgram", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    ax_fd_close(T, sv[1]);
    /* own SHUT_WR is S5's; modelled here by its flag: send fails EPIPE and still no SIGPIPE */
    nbpair();
    struct ax_sock *s;
    ax_sock_of_fd(T, sv[0], &s);
    s->tx_closed = 1;
    s0 = sigpipes;
    EXP_RC("s2_tx_closed_live_peer_epipe", ds(sv[0], "x", 1, 0), -AX_EPIPE);
    AXT_CHECK("s2_tx_closed_no_sigpipe", sigpipes == s0);
    closeall();
}

/* ---- blocking: modelled with the wait hook ---- */
static int hook_fd, hook_mode;
enum { H_NONE, H_SEND, H_DRAIN, H_CLOSE, H_EINTR };
static int hook(void *chan)
{
    char buf[AX_NET_DGRAM_MAX_BYTES];
    (void)chan;
    switch (hook_mode) {
    case H_SEND:  hook_mode = H_NONE; return ds(hook_fd, "late", 4, 0) == 4 ? 0 : -AX_EINTR;
    case H_DRAIN: hook_mode = H_NONE; return dr(hook_fd, buf, sizeof buf, 0) >= 0 ? 0 : -AX_EINTR;
    case H_CLOSE: hook_mode = H_NONE; ax_fd_close(T, hook_fd); return 0;
    default:      return -AX_EINTR;
    }
}
static void arm(int mode, int fd) { net_host_reset(); hook_mode = mode; hook_fd = fd; net_host_wait_hook(hook); }
static void disarm(void) { net_host_wait_hook(NULL); }

static void t_blocking(void)
{
    char b[16];
    /* blocking recv sleeps until a message arrives */
    mk(AX_SOCK_DGRAM);
    arm(H_SEND, sv[0]);
    EXP_RC("s2_blocking_recv_gets_message", dr(sv[1], b, sizeof b, 0), 4);
    AXT_CHECK("s2_blocking_recv_slept_once", net_host_wait_count() == 1);
    AXT_CHECK("s2_blocking_recv_slept_once.neg", !(net_host_wait_count() == 0));
    /* a blocking recv after peer close NEVER wakes on the close itself (Linux): the hook gets -EINTR and nothing else happens */
    arm(H_CLOSE, sv[0]);
    EXP_RC("s2_blocking_recv_after_close_sleeps_then_eintr", dr(sv[1], b, sizeof b, 0), -AX_EINTR);
    AXT_CHECK("s2_blocking_recv_after_close_waited", net_host_wait_count() >= 1);
    AXT_CHECK("s2_blocking_recv_after_close_waited.neg", !(net_host_wait_count() == 0));
    disarm();
    ax_fd_close(T, sv[1]);
    /* interrupted wait */
    mk(AX_SOCK_DGRAM);
    arm(H_EINTR, 0);
    EXP_RC("s2_blocking_recv_eintr", dr(sv[1], b, sizeof b, 0), -AX_EINTR);
    EXP_RC("s2_blocking_recv_eintr_one_wait", net_host_wait_count(), 1);
    disarm();
    /* MSG_DONTWAIT on a blocking socket does not sleep */
    net_host_reset();
    EXP_RC("s2_dontwait_recv_eagain", dr(sv[1], b, sizeof b, AX_MSG_DONTWAIT), -AX_EAGAIN);
    EXP_RC("s2_dontwait_recv_no_wait", net_host_wait_count(), 0);
    /* blocking send on a full queue sleeps until the receiver drains one message */
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ds(sv[0], "f", 1, 0);
    EXP_RC("s2_dontwait_send_full_eagain", ds(sv[0], "x", 1, AX_MSG_DONTWAIT), -AX_EAGAIN);
    EXP_RC("s2_dontwait_send_no_wait", net_host_wait_count(), 0);
    arm(H_DRAIN, sv[1]);
    EXP_RC("s2_blocking_send_released_by_drain", ds(sv[0], "y", 1, 0), 1);
    AXT_CHECK("s2_blocking_send_slept_once", net_host_wait_count() == 1);
    disarm();
    /* a bytes-full queue blocks a message that does not fit, and one drain makes it fit */
    closeall();
    mk(AX_SOCK_DGRAM);
    static char big[AX_NET_DGRAM_MAX_BYTES];
    ds(sv[0], big, 40000, 0);
    arm(H_DRAIN, sv[1]);
    EXP_RC("s2_blocking_send_waits_for_bytes", ds(sv[0], big, 40000, 0), 40000);
    AXT_CHECK("s2_blocking_send_waits_for_bytes_waited", net_host_wait_count() == 1);
    disarm();
    closeall();
    /* a blocked sender is released by the peer closing: ECONNREFUSED, not a hang and not success */
    mk(AX_SOCK_DGRAM);
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ds(sv[0], "f", 1, 0);
    arm(H_CLOSE, sv[1]);
    EXP_RC("s2_blocked_send_released_by_peer_close", ds(sv[0], "z", 1, 0), -AX_ECONNREFUSED);
    disarm();
    ax_fd_close(T, sv[0]);
    /* a blocked sender interrupted: EINTR, nothing queued, nothing leaked (t_leaks counts) */
    mk(AX_SOCK_DGRAM);
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ds(sv[0], "f", 1, 0);
    arm(H_EINTR, 0);
    EXP_RC("s2_blocked_send_eintr", ds(sv[0], "z", 1, 0), -AX_EINTR);
    disarm();
    int n = 0;
    while (dr(sv[1], b, sizeof b, AX_MSG_DONTWAIT) >= 0) n++;
    EXP_RC("s2_blocked_send_eintr_queued_nothing_extra", n, AX_NET_DGRAM_MAX_MSGS);
    closeall();
    /* nonblock set later through F_SETFL reaches the endpoint (setflags hook of S1) */
    mk(AX_SOCK_DGRAM);
    EXP_RC("s2_setfl_nonblock", ax_fd_set_flags(T, sv[1], AX_O_NONBLOCK), 0);
    net_host_reset();
    EXP_RC("s2_setfl_nonblock_recv_eagain", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    EXP_RC("s2_setfl_nonblock_no_wait", net_host_wait_count(), 0);
    closeall();
}

/* ---- recv_flags writes *out_flags on every return path ---- */
static void t_out_flags_paths(void)
{
    char b[8];
    unsigned of;
    nbpair();
    of = 0xdead;
    EXP_RC("s2_outflags_eagain_path_rc", drf(sv[1], b, sizeof b, 0, &of), -AX_EAGAIN);
    AXT_CHECK("s2_outflags_eagain_path_written", of == 0);
    AXT_CHECK("s2_outflags_eagain_path_written.neg", !(of == 0xdead));
    closeall();
    mk(AX_SOCK_DGRAM);
    arm(H_EINTR, 0);
    of = 0xdead;
    EXP_RC("s2_outflags_eintr_path_rc", drf(sv[1], b, sizeof b, 0, &of), -AX_EINTR);
    AXT_CHECK("s2_outflags_eintr_path_written", of == 0);
    disarm();
    closeall();
}

/* ---- leaks, rollback, allocation failure ---- */
static void t_leaks(void)
{
    char b[8];
    int live0 = net_host_allocs_live();
    for (int i = 0; i < 10; i++) { nbpair(); ds(sv[0], "x", 1, 0); ds(sv[0], "yy", 2, 0); ds(sv[1], "z", 1, 0); closeall(); }
    AXT_CHECK("s2_no_leak_queued_messages_freed_on_close", net_host_allocs_live() == live0);
    AXT_CHECK("s2_no_leak_queued_messages_freed_on_close.neg", !(net_host_allocs_live() == live0 + 1));
    nbpair();
    for (int i = 0; i < AX_NET_DGRAM_MAX_MSGS; i++) ds(sv[0], "full", 4, 0);
    ds(sv[0], "no", 2, 0);                                  /* EAGAIN: the pre-built node must be freed */
    ds(sv[0], gbig, AX_NET_DGRAM_MAX_BYTES + 5, 0);         /* EMSGSIZE path */
    ax_fd_close(T, sv[1]);
    ds(sv[0], "x", 1, 0);                                   /* ECONNREFUSED: node freed */
    ax_fd_close(T, sv[0]);
    AXT_CHECK("s2_no_leak_error_paths", net_host_allocs_live() == live0);
    /* allocation failure while creating a pair: nothing leaks, nothing stays open, sv untouched */
    int bad = 0;
    for (long k = 1; k <= 40; k++) {
        int out[2] = { -7, -7 };
        net_host_fail_after(k);
        int r = ax_net_socketpair(T, AX_AF_UNIX, AX_SOCK_DGRAM, 0, 0, out);
        net_host_fail_after(-1);
        if (r == 0) { ax_fd_close(T, out[0]); ax_fd_close(T, out[1]); }
        else if (out[0] != -7 || out[1] != -7) bad++;
        if (net_host_allocs_live() != live0) bad++;
    }
    AXT_CHECK("s2_alloc_failure_socketpair_clean", bad == 0);
    /* allocation failure on send: -ENOMEM, nothing queued, nothing leaked */
    nbpair();
    net_host_fail_after(1);
    EXP_RC("s2_send_alloc_failure_enomem", ds(sv[0], "x", 1, 0), -AX_ENOMEM);
    net_host_fail_after(-1);
    EXP_RC("s2_send_alloc_failure_queued_nothing", dr(sv[1], b, sizeof b, 0), -AX_EAGAIN);
    closeall();
    AXT_CHECK("s2_alloc_failure_send_clean", net_host_allocs_live() == live0);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    T = ax_fdtable_new();
    AXT_BEGIN("net_s2_dgram");
    t_dumpable();
    t_create();
    t_boundaries();
    t_wakes();
    t_zero_len();
    t_trunc();
    t_peek();
    t_limits();
    t_peer_close();
    t_blocking();
    t_out_flags_paths();
    t_leaks();
    AXT_SKIP("s2_scm_rights_on_messages_needs_S4");
    AXT_SKIP("s2_sendmsg_recvmsg_iovec_needs_S3");
    ax_fdtable_free(T);
    AXT_CHECK("s2_final_no_leak", net_host_allocs_live() == 0);
    AXT_END();
    return axt.fail ? 1 : 0;
}
