/* SPDX-License-Identifier: GPL-3.0-only */
/* net_api.h - the backend contract of the socket layer (T033, S0, L10-W02). The syscall glue (S6) and the host tests
 * call these; each is implemented by the slice named in the comment. Design: docs/SOCKET-DESIGN.md D§2.9 (explicit table
 * parameter: no hidden "current process"), D§6. Signatures follow W04's ax_socket_ops_t (docs/SOCKET-ABI-PROPOSAL.md Part 3)
 * plus the table. Return convention: a value >= 0 or -AX_Exxx. Declarations only; nothing here is compiled in S0.
 *
 * Only the entry points an existing slice implements are declared. Later slices append their own below their heading:
 * no slice edits another slice's lines. */
#ifndef AX_NET_API_H
#define AX_NET_API_H

#include <stddef.h>
#include <stdint.h>
#include "ax_net_compat.h"

/* The VFS fd table (kernel/fs/include/axfs/vfs.h:402). Forward declared so this header does not pull the fs headers;
 * the repeated typedef is valid C11. */
struct ax_fdtable;
typedef struct ax_fdtable ax_fdtable;

/* S1 (stream) and S2 (dgram): create a connected pair. `type` is the raw Linux argument (AX_SOCK_NONBLOCK and
 * AX_SOCK_CLOEXEC may be OR'd in); `flags` is reserved and must be 0. On success kfds[0], kfds[1] are installed in `t`
 * (lowest free numbers, in order). On failure nothing is installed and kfds is left untouched. */
int ax_net_socketpair(ax_fdtable *t, int domain, int type, int protocol, unsigned flags, int kfds[2]);

/* S3 (sendmsg/recvmsg), S4 (SCM_RIGHTS), S5 (shutdown, options, names): declared by those slices here. */

/* ---- S3 (L10-W04): message data path. Arguments are the raw syscall values: user addresses are uint64_t and are only ever
 * touched through ax_user_range_valid + ax_copy_{from,to}_user (kernel/net/sock_msg.h). Return bytes or -AX_Exxx. No fd passing:
 * a control message carrying descriptors gives -AX_EOPNOTSUPP until S4. ---- */
int64_t ax_net_sendmsg(ax_fdtable *t, int fd, uint64_t umsg, unsigned flags);
int64_t ax_net_recvmsg(ax_fdtable *t, int fd, uint64_t umsg, unsigned flags);
int64_t ax_net_sendto(ax_fdtable *t, int fd, uint64_t ubuf, uint64_t len, unsigned flags, uint64_t uaddr, int32_t addrlen);
int64_t ax_net_recvfrom(ax_fdtable *t, int fd, uint64_t ubuf, uint64_t len, unsigned flags, uint64_t uaddr, uint64_t uaddrlen);

#endif /* AX_NET_API_H */
