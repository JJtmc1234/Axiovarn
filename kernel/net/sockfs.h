/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sockfs.h - public entry points of slice S1 (docs/SOCKET-DESIGN.md section 1; T033, owner L10-W01). */
#ifndef AX_NET_SOCKFS_H
#define AX_NET_SOCKFS_H

#include <stddef.h>
#include <stdint.h>
#include <axfs/vfs.h>

/* socketpair(2) backend. domain must be AF_UNIX, protocol 0; type is the raw Linux argument
 * (base type, optionally | SOCK_NONBLOCK | SOCK_CLOEXEC); `flags` is reserved and must be 0.
 * On success kfds[0], kfds[1] are the lowest free descriptors of `t`, in order; on failure
 * kfds is untouched and nothing is left open (design 1.4, 1.11). Stage 1: SOCK_STREAM only
 * until slice S2 adds SOCK_DGRAM (-AX_ESOCKTNOSUPPORT before that). */
int ax_net_socketpair(ax_fdtable *t, int domain, int type, int protocol, unsigned flags, int kfds[2]);

/* S1 test/data-path helpers on a descriptor of `t`, kernel buffers only (S3 supersedes them with
 * sendmsg/recvmsg). Return bytes transferred or -AX_E* (-AX_EBADF, -AX_ENOTSOCK, ...). A send that
 * fails with -AX_EPIPE calls ax_net_raise_sigpipe() unless msg_flags has AX_MSG_NOSIGNAL. */
int64_t ax_net_stream_send(ax_fdtable *t, int fd, const void *buf, size_t n, unsigned msg_flags);
int64_t ax_net_stream_recv(ax_fdtable *t, int fd, void *buf, size_t n, unsigned msg_flags);

#endif
