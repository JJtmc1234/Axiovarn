/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_stream.c - AF_UNIX SOCK_STREAM data path (T033 S1, owner L10-W01).
 * Implements docs/SOCKET-DESIGN.md 1.5 (byte ring), 1.7 (EOF/EPIPE/ECONNRESET), 1.9 (nonblock), 4.2-4.4 (locking, wake order).
 * Each endpoint owns the ring its receiver reads; the sender copies into the PEER's ring under the pair lock.
 * No user copy and no allocation happens here (kernel buffers only). AX_SOCK_SMP_TODO: plain-int state, single CPU. */
#include "sock_internal.h"

static void mcopy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--) *dp++ = *sp++;
}

static int stream_init(struct ax_sock *s)
{
    s->rbuf = ax_alloc(AX_NET_STREAM_BUF);
    if (!s->rbuf) return -AX_ENOMEM;
    s->rcap = AX_NET_STREAM_BUF;
    s->tx_space = AX_NET_STREAM_BUF;      /* the peer's ring is the same size */
    return 0;
}

static void stream_release(struct ax_sock *s)
{
    ax_free(s->rbuf);
    s->rbuf = NULL;
}

/* Wait conditions: run with IRQs off and no lock, so only atomic loads (design 4.4). */
static int recv_ready(void *a)
{
    struct ax_sock *s = a;
    return AXN_LOAD(s->rcount) > 0 || AXN_LOAD(s->rx_eof) || AXN_LOAD(s->err);
}

static int send_ready(void *a)
{
    struct ax_sock *s = a;
    return AXN_LOAD(s->tx_space) > 0 || AXN_LOAD(s->tx_closed);
}

int64_t ax_sock_stream_send(struct ax_sock *s, const void *buf, size_t n, unsigned msg_flags)
{
    const uint8_t *src = buf;
    size_t done = 0;
    int nb = s->nonblock || (msg_flags & AX_MSG_DONTWAIT);
    if (n == 0) return 0;
    for (;;) {
        uint64_t fl;
        int rc = 0;
        size_t k = 0;
        struct ax_sock *peer;
        ax_net_lock_irqsave(&s->pair->lock, &fl);
        peer = s->peer;
        if (!peer || s->tx_closed) {
            rc = -AX_EPIPE;
        } else {
            size_t space = s->tx_space;
            k = n - done < space ? n - done : space;
            if (k) {
                size_t tail = (peer->rhead + peer->rcount) % peer->rcap;
                size_t first = peer->rcap - tail < k ? peer->rcap - tail : k;
                mcopy(peer->rbuf + tail, src + done, first);
                mcopy(peer->rbuf, src + done + first, k - first);
                AXN_STORE(peer->rcount, peer->rcount + (uint32_t)k);
                AXN_STORE(s->tx_space, s->tx_space - (uint32_t)k);
            }
        }
        ax_net_unlock_irqrestore(&s->pair->lock, fl);
        if (rc == -AX_EPIPE) {
            if (done) return (int64_t)done;
            if (!(msg_flags & AX_MSG_NOSIGNAL)) ax_net_raise_sigpipe();
            return -AX_EPIPE;
        }
        if (k) {
            ax_wake(&s->pair->rchan[1 - s->side]);   /* after unlock (design 4.4) */
            done += k;
            if (done == n) return (int64_t)done;
            continue;
        }
        if (nb) return done ? (int64_t)done : -AX_EAGAIN;
        rc = ax_wait_until(&s->pair->wchan[s->side], send_ready, s);
        if (rc < 0) return done ? (int64_t)done : rc;
    }
}

int64_t ax_sock_stream_recv(struct ax_sock *s, void *buf, size_t n, unsigned msg_flags)
{
    uint8_t *dst = buf;
    int nb = s->nonblock || (msg_flags & AX_MSG_DONTWAIT);
    int peek = (msg_flags & AX_MSG_PEEK) != 0;
    if (n == 0) return 0;
    for (;;) {
        uint64_t fl;
        int64_t ret = 0;
        int wake = 0, wait = 0;
        ax_net_lock_irqsave(&s->pair->lock, &fl);
        if (s->rcount) {
            size_t k = n < s->rcount ? n : s->rcount;
            size_t first = s->rcap - s->rhead < k ? s->rcap - s->rhead : k;
            mcopy(dst, s->rbuf + s->rhead, first);
            mcopy(dst + first, s->rbuf, k - first);
            if (!peek) {
                s->rhead = (s->rhead + (uint32_t)k) % s->rcap;
                AXN_STORE(s->rcount, s->rcount - (uint32_t)k);
                if (s->peer) AXN_STORE(s->peer->tx_space, s->peer->tx_space + (uint32_t)k);
                wake = 1;
            }
            ret = (int64_t)k;
        } else if (s->err) {
            ret = -(int64_t)s->err;            /* one-shot: reported once, then EOF */
            AXN_STORE(s->err, 0);
        } else if (s->rx_eof) {
            ret = 0;
        } else if (nb) {
            ret = -AX_EAGAIN;
        } else {
            wait = 1;
        }
        ax_net_unlock_irqrestore(&s->pair->lock, fl);
        if (wake) ax_wake(&s->pair->wchan[1 - s->side]);
        if (!wait) return ret;
        int rc = ax_wait_until(&s->pair->rchan[s->side], recv_ready, s);
        if (rc < 0) return rc;
    }
}

const struct ax_sock_type_ops ax_sock_stream_ops = {
    .init = stream_init, .release = stream_release,
    .send = ax_sock_stream_send, .recv = ax_sock_stream_recv,
};
