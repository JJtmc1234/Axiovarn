/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_internal.h - private objects of the socket layer (T033 S1, owner L10-W01).
 *
 * Implements docs/SOCKET-DESIGN.md section 1 (object model). Written once in slice S1 with every field
 * the later slices need (S2 datagram uses type_priv, S4 SCM_RIGHTS uses scm_priv/owner/inflight, S5 uses
 * shut_rd/shut_wr/sndbuf/rcvbuf/passcred), so no later slice has to edit this file.
 *
 * Locking (design 4.2): ONE lock per pair, struct ax_net_lock from ax_net_lock.h, irq-save. It protects
 * every field below EXCEPT the ones marked WAIT: those are also read by wait conditions, which run with no
 * lock and must be a few loads, so they are always accessed with AXN_LOAD/AXN_STORE (design 4.4). No
 * allocation, user copy, ax_fd_* call or sleep happens with the lock held.
 * AX_SOCK_SMP_TODO: the lock is interrupt-flag save/restore until L04's spinlock exists; plain ints here
 * are not SMP safe (design 2.10); ax_net_lock.h carries the build assert. */
#ifndef AX_NET_SOCK_INTERNAL_H
#define AX_NET_SOCK_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include <axfs/vfs.h>
#include <axfs/wait.h>
#include "ax_net_compat.h"
#include "ax_net_limits.h"
#include "ax_net_lock.h"

#define AXN_LOAD(f)     __atomic_load_n(&(f), __ATOMIC_ACQUIRE)
#define AXN_STORE(f, v) __atomic_store_n(&(f), (v), __ATOMIC_RELEASE)

struct ax_sock;

/* One per socket type. S1 fills stream; S2 supplies ax_sock_dgram_ops (S1 defines a weak empty default). */
struct ax_sock_type_ops {
    int     (*init)(struct ax_sock *s);       /* allocate per-type state, set rcap/tx_space; -AX_ENOMEM */
    void    (*release)(struct ax_sock *s);    /* free per-type state; called with NO lock held */
    int64_t (*send)(struct ax_sock *s, const void *buf, size_t n, unsigned msg_flags);
    int64_t (*recv)(struct ax_sock *s, void *buf, size_t n, unsigned msg_flags);
    /* Optional (S3 recvmsg, agreed with L10-W01): like recv, plus *out_flags. NULL: S3 uses recv with out_flags 0 (stream).
     * 1. n may be 0; a datagram must still be consumed (except under AX_MSG_PEEK).
     * 2. Under AX_MSG_PEEK the datagram stays queued, but AX_MSG_TRUNC is still reported if the buffer was smaller.
     * 3. Returns the bytes copied (never the real datagram length); truncation is reported ONLY through AX_MSG_TRUNC in *out_flags.
     * 4. *out_flags is written on EVERY return path, errors included (the caller also initialises it to 0). */
    int64_t (*recv_flags)(struct ax_sock *s, void *buf, size_t n, unsigned msg_flags, unsigned *out_flags);
};
extern const struct ax_sock_type_ops ax_sock_stream_ops;
extern const struct ax_sock_type_ops ax_sock_dgram_ops;     /* weak, all NULL until S2 */

struct ax_sockpair {
    struct ax_net_lock lock;
    uint32_t refs;                       /* live endpoints, atomic: the last release frees the pair AFTER its wakes */
    /* Wait channels live here, not in the sockets: the pair outlives both endpoints' wakes, so a release
     * can wake the survivor without touching memory that the survivor's own release may free.
     * Only their addresses matter. Indexed by side (0/1).
     * rchan[i]: data, EOF or error for side i's receiver.  wchan[i]: space or closure for side i's sender. */
    char rchan[2], wchan[2];
};

struct ax_sock {
    struct ax_sockpair *pair;
    struct ax_sock *peer;                /* NULL once the peer's inode was released (under the pair lock) */
    ax_inode *inode;
    int type;                            /* AX_SOCK_STREAM or AX_SOCK_DGRAM */
    const struct ax_sock_type_ops *tops;

    int side;                            /* 0 or 1 within the pair */
    uint32_t nonblock;                   /* O_NONBLOCK of this endpoint (inode : file is 1:1 in stage 1) */

    /* WAIT: read by conditions without a lock. */
    uint32_t rcount;                     /* stream: bytes in the receive ring */
    uint32_t rx_eof;                     /* nonzero: no more data will arrive (peer closed or shut its write side) */
    uint32_t err;                        /* pending one-shot error (ECONNRESET), 0 if none */
    uint32_t tx_space;                   /* stream: free bytes in the PEER's receive ring (the peer keeps it current) */
    uint32_t tx_closed;                  /* nonzero: a send fails with EPIPE (peer gone / shut / own SHUT_WR) */

    /* stream receive ring (type_ops stream) */
    uint8_t *rbuf;
    uint32_t rcap, rhead;

    uint32_t shut_rd, shut_wr;           /* S5: own shutdown state */
    uint32_t sndbuf, rcvbuf, passcred;   /* S5: option storage */
    uint64_t owner;                      /* S4: id of the process that created the socket (ax_fdtable_owner) */
    uint32_t inflight;                   /* S4: files charged to this socket's owner bucket */
    void *type_priv;                     /* S2: datagram queue */
    void *scm_priv;                      /* S4: fd batches */
};

extern const ax_fs_ops ax_sockfs_ops;

#define AXN_RCHAN(s) ((void *)&(s)->pair->rchan[(s)->side])
#define AXN_WCHAN(s) ((void *)&(s)->pair->wchan[(s)->side])

/* Stream core, sock_stream.c. Return bytes or -AX_E*. MSG_* from ax_net_compat.h. */
int64_t ax_sock_stream_send(struct ax_sock *s, const void *buf, size_t n, unsigned msg_flags);
int64_t ax_sock_stream_recv(struct ax_sock *s, void *buf, size_t n, unsigned msg_flags);

/* The socket behind an inode / descriptor, or NULL / error. */
struct ax_sock *ax_sock_of_inode(ax_inode *ino);
int ax_sock_of_fd(ax_fdtable *t, int fd, struct ax_sock **out);   /* -AX_EBADF, -AX_ENOTSOCK */

/* Weak hooks (S1 supplies no-op defaults; the later slice that owns the behaviour defines the strong version). */
void ax_net_raise_sigpipe(void);                 /* S6/T025: deliver SIGPIPE to the caller; no-op until then */
void ax_sock_scm_flush(struct ax_sock *s);       /* S4: release in-flight files queued on s */

#endif
