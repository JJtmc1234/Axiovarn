/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_dgram.c - AF_UNIX SOCK_DGRAM data path (T033 S2, owner L10-W03).
 * Implements docs/SOCKET-DESIGN.md 1.6 (message list, limits, truncation) and 1.8 (peer-gone rules). It fills the dgram
 * entry that S1 left weak in sockfs.c; sockfs.c and sock_internal.h are not edited. Kernel buffers only: no user copy.
 *
 * Rules (EXACT = same as the Linux host oracle, docs/SOCKET-COMPAT-TESTS.md section 4):
 *  - one send = one message, boundaries kept; a zero-length message is allowed and uses one slot (EXACT);
 *  - a message is all or nothing: larger than AX_NET_DGRAM_MAX_BYTES -> -AX_EMSGSIZE; no room now -> block / -AX_EAGAIN;
 *  - recv with a short buffer copies what fits, discards the rest, reports MSG_TRUNC (EXACT);
 *  - after the peer closed, queued messages are still delivered, then recv gives -AX_EAGAIN or sleeps for ever (EXACT: Linux
 *    never wakes a datagram reader on peer close); send gives -AX_ECONNREFUSED and no SIGPIPE (EXACT);
 *  - queue depth 16 messages / 65536 bytes (DEVIATION from Linux, bounded kernel memory).
 * Locking: the pair lock (design 4.2) covers both queues. Nothing is allocated, freed or copied to a caller buffer with the
 * lock held, except a MSG_PEEK copy (kernel to kernel, at most 64 KiB). Wakes come after unlock (design 4.4).
 * AX_SOCK_SMP_TODO: plain-int state, single CPU. */
#include "sock_dgram.h"

static void mcopy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--) *dp++ = *sp++;
}

static struct ax_dgram_q *dq_of(struct ax_sock *s) { return s->type_priv; }

static int dgram_init(struct ax_sock *s)
{
    struct ax_dgram_q *q = ax_alloc(sizeof *q);
    if (!q) return -AX_ENOMEM;            /* sock_new frees the socket itself on failure; nothing else is held here */
    q->peer_free_bytes = AX_NET_DGRAM_MAX_BYTES;
    s->type_priv = q;
    s->tx_space = AX_NET_DGRAM_MAX_MSGS;  /* free slots in the peer's queue; both queues start empty */
    return 0;
}

/* Called with NO lock held, after the inode's last reference went (sockfs.c s_release -> sock_free). */
static void dgram_release(struct ax_sock *s)
{
    struct ax_dgram_q *q = dq_of(s);
    if (!q) return;
    while (q->head) {
        struct ax_dgram_msg *m = q->head;
        q->head = m->next;
        ax_free(m);
    }
    ax_free(q);
    s->type_priv = NULL;
}

/* Wait conditions run with IRQs off and no lock: atomic loads of the waiter's own fields only (design 4.4). The receive
 * condition is exactly "a message is queued": a peer close must NOT make it true, or a blocking recv would spin. */
static int recv_ready(void *a)
{
    struct ax_sock *s = a;
    return AXN_LOAD(s->rcount) > 0;
}

struct send_wait { struct ax_sock *s; uint32_t need; };

static int send_ready(void *a)
{
    struct send_wait *w = a;
    struct ax_sock *s = w->s;
    return AXN_LOAD(s->tx_closed) ||
           (AXN_LOAD(s->tx_space) > 0 && AXN_LOAD(dq_of(s)->peer_free_bytes) >= w->need);
}

static int64_t dgram_send(struct ax_sock *s, const void *buf, size_t n, unsigned msg_flags)
{
    struct ax_dgram_msg *m;
    int nb = s->nonblock || (msg_flags & AX_MSG_DONTWAIT);
    if (n > AX_NET_DGRAM_MAX_BYTES) return -AX_EMSGSIZE;      /* before anything else; nothing is queued */
    m = ax_alloc(sizeof *m + n);                              /* allocated and filled before the lock, reused on retries */
    if (!m) return -AX_ENOMEM;
    m->len = (uint32_t)n;
    mcopy(m->data, buf, n);
    for (;;) {
        uint64_t fl;
        int64_t rc = 0;
        int queued = 0;
        struct ax_sock *peer;
        ax_net_lock_irqsave(&s->pair->lock, &fl);
        peer = s->peer;
        if (!peer) {
            rc = -AX_ECONNREFUSED;                            /* peer closed: no SIGPIPE for datagrams (design 1.8) */
        } else if (s->tx_closed) {
            rc = -AX_EPIPE;                                   /* own SHUT_WR (S5 sets it): EPIPE, still no SIGPIPE */
        } else if (s->tx_space > 0 && dq_of(s)->peer_free_bytes >= n) {
            struct ax_dgram_q *pq = dq_of(peer);
            m->next = NULL;
            if (pq->tail) pq->tail->next = m; else pq->head = m;
            pq->tail = m;
            pq->nmsgs++;
            pq->bytes += (uint32_t)n;
            AXN_STORE(peer->rcount, pq->nmsgs);
            AXN_STORE(s->tx_space, s->tx_space - 1);
            AXN_STORE(dq_of(s)->peer_free_bytes, dq_of(s)->peer_free_bytes - (uint32_t)n);
            queued = 1;
        }
        ax_net_unlock_irqrestore(&s->pair->lock, fl);
        if (queued) {
            ax_wake(&s->pair->rchan[1 - s->side]);            /* after unlock (design 4.4) */
            return (int64_t)n;
        }
        if (rc) {
            ax_free(m);
            return rc;
        }
        if (nb) {
            ax_free(m);
            return -AX_EAGAIN;
        }
        {
            struct send_wait w = { s, (uint32_t)n };
            rc = ax_wait_until(&s->pair->wchan[s->side], send_ready, &w);
        }
        if (rc < 0) {
            ax_free(m);
            return rc;
        }
    }
}

/* recv_flags contract (sock_internal.h): *out_flags is written first, so every return path, errors included, has set it. */
static int64_t dgram_recv_flags(struct ax_sock *s, void *buf, size_t n, unsigned in_flags, unsigned *out_flags)
{
    int nb = s->nonblock || (in_flags & AX_MSG_DONTWAIT);
    int peek = (in_flags & AX_MSG_PEEK) != 0;
    *out_flags = 0;
    for (;;) {
        uint64_t fl;
        struct ax_dgram_msg *m;
        struct ax_dgram_q *q = dq_of(s);
        struct ax_sock *peer;
        size_t k = 0;
        ax_net_lock_irqsave(&s->pair->lock, &fl);
        m = q->head;
        if (m && peek) {                                      /* copy, leave the message queued */
            k = n < m->len ? n : m->len;
            mcopy(buf, m->data, k);
            if (m->len > n) *out_flags |= AX_MSG_TRUNC;     /* m is still queued: read it only under the lock */
            ax_net_unlock_irqrestore(&s->pair->lock, fl);
            return (int64_t)k;
        }
        if (m) {
            q->head = m->next;
            if (!q->head) q->tail = NULL;
            q->nmsgs--;
            q->bytes -= m->len;
            AXN_STORE(s->rcount, q->nmsgs);
            peer = s->peer;
            if (peer) {                                       /* give the sender its slot and bytes back */
                AXN_STORE(peer->tx_space, peer->tx_space + 1);
                AXN_STORE(dq_of(peer)->peer_free_bytes, dq_of(peer)->peer_free_bytes + m->len);
            }
            ax_net_unlock_irqrestore(&s->pair->lock, fl);
            k = n < m->len ? n : m->len;
            mcopy(buf, m->data, k);
            if (m->len > n) *out_flags |= AX_MSG_TRUNC;
            ax_free(m);
            ax_wake(&s->pair->wchan[1 - s->side]);            /* after unlock (design 4.4) */
            return (int64_t)k;
        }
        ax_net_unlock_irqrestore(&s->pair->lock, fl);
        if (nb) return -AX_EAGAIN;                            /* also after the peer closed (EXACT) */
        {
            int rc = ax_wait_until(&s->pair->rchan[s->side], recv_ready, s);
            if (rc < 0) return rc;
        }
    }
}

static int64_t dgram_recv(struct ax_sock *s, void *buf, size_t n, unsigned msg_flags)
{
    unsigned ignored;
    return dgram_recv_flags(s, buf, n, msg_flags, &ignored);
}

/* Strong definition: overrides the weak all-NULL one in sockfs.c, which is what turns SOCK_DGRAM on. */
const struct ax_sock_type_ops ax_sock_dgram_ops = {
    .init = dgram_init, .release = dgram_release,
    .send = dgram_send, .recv = dgram_recv, .recv_flags = dgram_recv_flags,
};
