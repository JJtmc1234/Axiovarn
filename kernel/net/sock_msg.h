/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_msg.h - msghdr / iovec / cmsg parsing for sendmsg and recvmsg (T033 S3, owner L10-W04).
 * Implements docs/SOCKET-DESIGN.md D§5 (user-pointer rules). Pure helpers: no queue, no socket, no lock.
 * Every user address goes through ax_user_range_valid() and then ONE of ax_copy_from_user / ax_copy_to_user into or out of a
 * kernel buffer; kernel code never dereferences a user address and never reads a user struct twice.
 * Labels in comments: D§n = design section; LINUX = observed on the host (W04/W02 probes); PROPOSAL = our choice. */
#ifndef AX_NET_SOCK_MSG_H
#define AX_NET_SOCK_MSG_H

#include <stddef.h>
#include <stdint.h>
#include "ax_net_compat.h"
#include "ax_net_limits.h"

/* The two faulting copies (kernel/syscall/usercopy.c; declared identically in <ax/syscall_dispatch.h>, a repeated declaration
 * with the same type is valid C). Return 0 or -AX_EFAULT. */
int ax_copy_from_user(void *dst, uint64_t user_src, size_t len);
int ax_copy_to_user(uint64_t user_dst, const void *src, size_t len);

#define AX_NET_IOV_MAX     1024      /* msg_iovlen above this: -AX_EMSGSIZE (D§5.3; writev's own cap is EINVAL, on purpose) */
#define AX_NET_NAME_MAX    128       /* sizeof(struct sockaddr_storage); msg_namelen above this or negative: -AX_EINVAL (D§5.3) */
#define AX_NET_IOV_INLINE  8         /* iovec entries kept on the stack; more are allocated (bounded by AX_NET_IOV_MAX) */
#define AX_NET_SSIZE_MAX   INT64_MAX

/* Flags with a stage-1 meaning. Everything else is ignored like Linux (LINUX: bits 0x1000, 0x10000, 0x100000 accepted and
 * ignored), except the ones named here. */
#define AX_NET_SEND_FLAGS  (AX_MSG_DONTWAIT | AX_MSG_NOSIGNAL)
#define AX_NET_MSG_FLAG_BAD 0x80000000u   /* LINUX: the sign bit gives -AX_EINVAL on send and recv */

/* Kernel copy of the iovec array plus the validated total. */
struct ax_net_iovs {
	struct ax_iovec *v;
	uint32_t n;
	uint64_t total;
	int heap;
	struct ax_iovec inl[AX_NET_IOV_INLINE];
};
struct ax_net_iovcur { uint32_t idx; uint64_t off; };

/* A copied-in destination name (sendmsg only). len == 0: no name. */
struct ax_net_name { uint32_t len; uint8_t b[AX_NET_NAME_MAX]; };

/* Send/recv flag screening. Return 0 or -AX_EINVAL / -AX_EOPNOTSUPP. */
int ax_net_send_flags_check(unsigned flags);
int ax_net_recv_flags_check(unsigned flags);

/* msghdr: ONE copy of the 56 bytes from user memory, then checks on the kernel copy (order: namelen, iovlen, controllen
 * cap, control pointer). -AX_EFAULT / -AX_EINVAL (namelen) / -AX_EMSGSIZE (iovlen) / -AX_ENOBUFS (controllen). */
int ax_net_msg_copy_in(uint64_t umsg, struct ax_msghdr *kmsg);
int ax_net_msg_check(const struct ax_msghdr *k);

/* iovec array: each 16 byte entry copied from user memory exactly once, in a bounded loop. iov_len above SSIZE_MAX is
 * -AX_EINVAL BEFORE it is added; the running sum is overflow checked at EVERY step (-AX_EINVAL). Allocates above
 * AX_NET_IOV_INLINE entries (-AX_ENOMEM). Always call ax_net_iov_free() on success. */
int ax_net_iov_load(uint64_t uiov, uint64_t iovlen, struct ax_net_iovs *o);
void ax_net_iov_free(struct ax_net_iovs *o);
/* Data movement across the entries, through the faulting copies. Return the bytes moved (less than n only at the end of the
 * iovecs), or the bytes moved before a fault, or -AX_EFAULT if nothing moved. */
int64_t ax_net_iov_read(const struct ax_net_iovs *v, struct ax_net_iovcur *c, void *kdst, size_t n);
int64_t ax_net_iov_write(const struct ax_net_iovs *v, struct ax_net_iovcur *c, const void *ksrc, size_t n);

/* Destination name (sendmsg/sendto): NULL pointer or length 0 -> no name (LINUX: also a NULL name with a nonzero length).
 * len must already be 0..AX_NET_NAME_MAX. -AX_EFAULT. */
int ax_net_name_load(uint64_t uname, int32_t namelen, struct ax_net_name *o);
/* What a name means on a connected pair (stage 1 has no bound names): 0 if there is no name; stream -> -AX_EISCONN; datagram
 * -> -AX_ENOENT for an AF_UNIX path, -AX_EINVAL for anything else (LINUX, W02 f972b534). An abstract name (sun_path[0] == 0,
 * length > 2) is NOT PROBED; it falls under "anything else" here. */
int ax_net_name_check(const struct ax_net_name *nm, int sock_type);

/* Control buffer: copy in (<= AX_NET_CMSG_MAX bytes, ax_alloc'd, free with ax_free), then validate the kernel copy.
 * Stage 1 accepts only SOL_SOCKET + SCM_RIGHTS, payload a multiple of 4, at most AX_SCM_MAX_FD descriptors in total
 * (-AX_EINVAL otherwise; SCM_CREDENTIALS and unknown levels/types are rejected: accepted deviation D§10). *nfds gets the count. */
int ax_net_ctl_load(uint64_t uctl, uint64_t len, uint8_t **out);
int ax_net_cmsg_validate(const uint8_t *ctl, uint64_t len, uint32_t *nfds);
/* Build one cmsg into the kernel buffer kbuf (capacity kcap, bytes already used in *used), Linux put_cmsg rules: no room for the
 * header: nothing written, *flags |= AX_MSG_CTRUNC; data does not fit: truncated, *flags |= AX_MSG_CTRUNC; padding zeroed. */
void ax_net_cmsg_build(uint8_t *kbuf, uint64_t kcap, uint64_t *used, int level, int type, const void *data, uint32_t dlen,
		       unsigned *flags);

#endif
