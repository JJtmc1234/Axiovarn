/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_dgram.h - datagram queue layout (T033 S2, owner L10-W03). Layout only; no entry point is exported:
 * S3 reaches the dgram recv through ax_sock_type_ops.recv_flags (sock_internal.h).
 * Implements docs/SOCKET-DESIGN.md 1.6 and 1.8. The layout is public so that S4 (SCM_RIGHTS fds riding on a message,
 * ax_sock_scm_flush) can use it without editing sock_dgram.c: S2 always leaves nfds 0 and files NULL.
 * AX_SOCK_SMP_TODO: plain-int state under the pair lock, single CPU (design 2.10). */
#ifndef AX_NET_SOCK_DGRAM_H
#define AX_NET_SOCK_DGRAM_H

#include "sock_internal.h"

/* One queued datagram. Allocated by the sender before it takes the pair lock; freed by the receiver after dequeue. */
struct ax_dgram_msg {
    struct ax_dgram_msg *next;
    uint32_t len;                 /* payload bytes, 0 allowed */
    uint32_t nfds;                /* S4: in-flight files carried by this message (S2: always 0) */
    void *files;                  /* S4: the files; S2: NULL. Owned by whoever dequeues the message */
    uint8_t data[];
};

/* The receive queue of one endpoint, kept in ax_sock.type_priv. All fields are protected by the pair lock, except
 * peer_free_bytes, which is also read by the sender's wait condition with AXN_LOAD (design 4.4). ax_sock.rcount mirrors
 * nmsgs (WAIT); ax_sock.tx_space holds the free message slots of the PEER's queue (the peer keeps it current). */
struct ax_dgram_q {
    struct ax_dgram_msg *head, *tail;
    uint32_t nmsgs;               /* queued messages in THIS endpoint's queue (<= AX_NET_DGRAM_MAX_MSGS) */
    uint32_t bytes;               /* queued payload bytes in THIS endpoint's queue (<= AX_NET_DGRAM_MAX_BYTES) */
    uint32_t peer_free_bytes;     /* WAIT: free payload bytes in the PEER's queue, maintained like tx_space */
};

#endif
