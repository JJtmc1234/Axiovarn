/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_sendrecv.c - sendmsg / recvmsg / sendto / recvfrom data path (T033 S3, owner L10-W04).
 * Ties the pure parsing of sock_msg.c to the per type ops (tops->send / recv / recv_flags). No fd passing: a control message that
 * carries descriptors is refused with -AX_EOPNOTSUPP until S4 plugs in (design D§2). Design D§5, D§6, D§1.7.
 * Order of checks in sendmsg (LINUX: the descriptor is looked up first): flags, fd, msghdr copy, msghdr checks, iovec, name,
 * control, then the data. Locks: none here; the type ops take the pair lock. No allocation or user copy happens with a lock held.
 * HOST-MODEL tested only (tests/host/net/test_s3_msg.c). */
#include <ax/user_range.h>
#include "sock_internal.h"
#include "sock_msg.h"
#include "net_api.h"

#define AX_NET_BOUNCE 4096                    /* stream send bounce buffer, like AX_IO_CHUNK */

static int64_t send_stream(struct ax_sock *s, const struct ax_net_iovs *iov, unsigned flags)
{
	struct ax_net_iovcur cur = { 0, 0 };
	uint64_t limit = iov->total < AX_NET_IO_MAX ? iov->total : AX_NET_IO_MAX;   /* longer sends are cut: partial count */
	uint64_t done = 0;
	size_t bn = limit < AX_NET_BOUNCE ? (size_t)limit : AX_NET_BOUNCE;
	uint8_t *kbuf;
	int64_t ret = 0;
	if (limit == 0)
		return s->tops->send(s, "", 0, flags);
	kbuf = ax_alloc(bn);
	if (!kbuf)
		return -AX_ENOMEM;
	while (done < limit) {
		size_t want = limit - done < bn ? (size_t)(limit - done) : bn;
		int64_t got = ax_net_iov_read(iov, &cur, kbuf, want);
		int64_t sent;
		if (got < 0) {                          /* fault before any byte of this chunk: the bytes already sent, else EFAULT */
			ret = done ? (int64_t)done : got;
			goto out;
		}
		if (got == 0)
			break;
		sent = s->tops->send(s, kbuf, (size_t)got, flags);
		if (sent < 0) {
			ret = done ? (int64_t)done : sent;
			goto out;
		}
		done += (uint64_t)sent;
		if ((uint64_t)sent < (uint64_t)got || (uint64_t)got < want)     /* partial send, or a fault cut the chunk */
			break;
	}
	ret = (int64_t)done;
out:
	ax_free(kbuf);
	return ret;
}

static int64_t send_dgram(struct ax_sock *s, const struct ax_net_iovs *iov, unsigned flags)
{
	struct ax_net_iovcur cur = { 0, 0 };
	uint8_t *kbuf;
	int64_t got, ret;
	if (iov->total > AX_NET_DGRAM_MAX_BYTES)
		return -AX_EMSGSIZE;                    /* checked before anything is allocated or copied */
	kbuf = ax_alloc(iov->total ? iov->total : 1);
	if (!kbuf)
		return -AX_ENOMEM;
	got = ax_net_iov_read(iov, &cur, kbuf, (size_t)iov->total);
	/* A datagram is all or nothing: a fault midway queues nothing (a stream returns the bytes done instead). */
	if (got < 0 || (uint64_t)got != iov->total)
		ret = got < 0 ? got : -AX_EFAULT;
	else
		ret = s->tops->send(s, kbuf, (size_t)iov->total, flags);
	ax_free(kbuf);
	return ret;
}

static int64_t do_send(struct ax_sock *s, const struct ax_net_iovs *iov, const struct ax_net_name *nm, uint32_t nfds, unsigned flags)
{
	int rc = ax_net_name_check(nm, s->type);
	if (rc < 0)
		return rc;
	if (nfds)
		return -AX_EOPNOTSUPP;                  /* S4 (SCM_RIGHTS) not built: nothing is queued */
	if (!s->tops || !s->tops->send)
		return -AX_ENOSYS;
	flags &= AX_NET_SEND_FLAGS;
	return s->type == AX_SOCK_STREAM ? send_stream(s, iov, flags) : send_dgram(s, iov, flags);
}

/* Receive into the iovecs through ONE bounce buffer: a stream recv returns what is available up to the buffer in one call. */
static int64_t do_recv(struct ax_sock *s, const struct ax_net_iovs *iov, unsigned flags, unsigned *oflags)
{
	struct ax_net_iovcur cur = { 0, 0 };
	size_t bn = iov->total < AX_NET_DGRAM_MAX_BYTES ? (size_t)iov->total : AX_NET_DGRAM_MAX_BYTES;
	uint8_t *kbuf;
	int64_t r, w;
	*oflags = 0;
	if (!s->tops || (!s->tops->recv && !s->tops->recv_flags))
		return -AX_ENOSYS;
	kbuf = ax_alloc(bn ? bn : 1);
	if (!kbuf)
		return -AX_ENOMEM;
	flags &= AX_MSG_DONTWAIT | AX_MSG_PEEK;
	if (s->tops->recv_flags)
		r = s->tops->recv_flags(s, kbuf, bn, flags, oflags);
	else
		r = s->tops->recv(s, kbuf, bn, flags);
	if (r > 0) {
		w = ax_net_iov_write(iov, &cur, kbuf, (size_t)r);
		if (w < 0)
			r = w;                          /* EFAULT before any byte was delivered */
		else if (w < r)
			r = w;                          /* a fault cut the copy out: the bytes delivered */
	}
	ax_free(kbuf);
	return r;
}

int64_t ax_net_sendmsg(ax_fdtable *t, int fd, uint64_t umsg, unsigned flags)
{
	struct ax_sock *s;
	struct ax_msghdr km;
	struct ax_net_iovs iov = { .v = NULL };
	struct ax_net_name nm;
	uint8_t *ctl = NULL;
	uint32_t nfds = 0;
	int64_t ret;
	int rc = ax_net_send_flags_check(flags);
	if (rc < 0)
		return rc;
	if ((rc = ax_sock_of_fd(t, fd, &s)) < 0)
		return rc;
	if ((rc = ax_net_msg_copy_in(umsg, &km)) < 0)             /* the ONE read of the user msghdr; user msg_flags is never used */
		return rc;
	if ((rc = ax_net_msg_check(&km)) < 0)
		return rc;
	if ((rc = ax_net_iov_load((uint64_t)(uintptr_t)km.msg_iov, km.msg_iovlen, &iov)) < 0)
		return rc;
	if ((rc = ax_net_name_load((uint64_t)(uintptr_t)km.msg_name, km.msg_namelen, &nm)) < 0) {
		ret = rc;
		goto out;
	}
	if ((rc = ax_net_ctl_load((uint64_t)(uintptr_t)km.msg_control, km.msg_controllen, &ctl)) < 0) {
		ret = rc;
		goto out;
	}
	if (ctl && (rc = ax_net_cmsg_validate(ctl, km.msg_controllen, &nfds)) < 0) {
		ret = rc;
		goto out;
	}
	ret = do_send(s, &iov, &nm, nfds, flags);
out:
	if (ctl)
		ax_free(ctl);
	ax_net_iov_free(&iov);
	return ret;
}

int64_t ax_net_recvmsg(ax_fdtable *t, int fd, uint64_t umsg, unsigned flags)
{
	struct ax_sock *s;
	struct ax_msghdr km;
	struct ax_net_iovs iov = { .v = NULL };
	unsigned oflags = 0;
	int64_t ret;
	int rc = ax_net_recv_flags_check(flags);
	if (rc < 0)
		return rc;
	if ((rc = ax_sock_of_fd(t, fd, &s)) < 0)
		return rc;
	if ((rc = ax_net_msg_copy_in(umsg, &km)) < 0)
		return rc;
	if ((rc = ax_net_msg_check(&km)) < 0)
		return rc;
	if ((rc = ax_net_iov_load((uint64_t)(uintptr_t)km.msg_iov, km.msg_iovlen, &iov)) < 0)
		return rc;
	ret = do_recv(s, &iov, flags, &oflags);
	ax_net_iov_free(&iov);
	if (ret < 0)
		return ret;
	/* Write back ONLY msg_namelen, msg_controllen, msg_flags (offsets 8, 40, 48); the pointer fields are never written.
	 * A socketpair has no peer name and S3 produces no control data, so both lengths are 0. */
	{
		int32_t zero32 = 0, fl = (int32_t)oflags;
		uint64_t zero64 = 0;
		if (!ax_user_range_valid(umsg + __builtin_offsetof(struct ax_msghdr, msg_namelen), 4) ||
		    ax_copy_to_user(umsg + __builtin_offsetof(struct ax_msghdr, msg_namelen), &zero32, 4) < 0 ||
		    !ax_user_range_valid(umsg + __builtin_offsetof(struct ax_msghdr, msg_controllen), 8) ||
		    ax_copy_to_user(umsg + __builtin_offsetof(struct ax_msghdr, msg_controllen), &zero64, 8) < 0 ||
		    !ax_user_range_valid(umsg + __builtin_offsetof(struct ax_msghdr, msg_flags), 4) ||
		    ax_copy_to_user(umsg + __builtin_offsetof(struct ax_msghdr, msg_flags), &fl, 4) < 0)
			return -AX_EFAULT;                 /* LINUX: a failed write back is EFAULT even though the data was consumed */
	}
	return ret;
}

int64_t ax_net_sendto(ax_fdtable *t, int fd, uint64_t ubuf, uint64_t len, unsigned flags, uint64_t uaddr, int32_t addrlen)
{
	struct ax_sock *s;
	struct ax_net_iovs iov;
	struct ax_net_name nm;
	int rc = ax_net_send_flags_check(flags);
	if (rc < 0)
		return rc;
	if ((rc = ax_sock_of_fd(t, fd, &s)) < 0)
		return rc;
	if (addrlen < 0 || addrlen > AX_NET_NAME_MAX)               /* LINUX: -1 and 129 both EINVAL, before EISCONN */
		return -AX_EINVAL;
	if (len > (uint64_t)AX_NET_SSIZE_MAX)
		return -AX_EINVAL;
	iov.v = iov.inl;
	iov.n = 1;
	iov.heap = 0;
	iov.total = len;
	iov.inl[0].iov_base = (void *)(uintptr_t)ubuf;
	iov.inl[0].iov_len = len;
	if ((rc = ax_net_name_load(uaddr, addrlen, &nm)) < 0)
		return rc;
	return do_send(s, &iov, &nm, 0, flags);
}

int64_t ax_net_recvfrom(ax_fdtable *t, int fd, uint64_t ubuf, uint64_t len, unsigned flags, uint64_t uaddr, uint64_t uaddrlen)
{
	struct ax_sock *s;
	struct ax_net_iovs iov;
	unsigned oflags = 0;
	int32_t alen = 0, zero = 0;
	int64_t ret;
	int rc = ax_net_recv_flags_check(flags);
	if (rc < 0)
		return rc;
	if ((rc = ax_sock_of_fd(t, fd, &s)) < 0)
		return rc;
	/* LINUX (probed): a NULL addr ignores addrlen entirely and does not write it; addr without addrlen is EFAULT; a negative
	 * addrlen is EINVAL. addrlen is read first, once. */
	if (uaddr) {
		if (!uaddrlen || !ax_user_range_valid(uaddrlen, 4) || ax_copy_from_user(&alen, uaddrlen, 4) < 0)
			return -AX_EFAULT;
		if (alen < 0)
			return -AX_EINVAL;
	}
	if (len > (uint64_t)AX_NET_SSIZE_MAX)
		return -AX_EINVAL;
	iov.v = iov.inl;
	iov.n = 1;
	iov.heap = 0;
	iov.total = len;
	iov.inl[0].iov_base = (void *)(uintptr_t)ubuf;
	iov.inl[0].iov_len = len;
	ret = do_recv(s, &iov, flags, &oflags);
	if (ret < 0)
		return ret;
	if (uaddr && (!ax_user_range_valid(uaddrlen, 4) || ax_copy_to_user(uaddrlen, &zero, 4) < 0))
		return -AX_EFAULT;                              /* a socketpair has no peer name: length 0, nothing written to addr */
	return ret;
}
