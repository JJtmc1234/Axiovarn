/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/net/sock_msg.c - msghdr / iovec / cmsg parsing (T033 S3, owner L10-W04). Design D§5; see sock_msg.h.
 * No queue, no socket, no lock here. Allocation (ax_alloc) and user copies happen only in this file's callers' lock-free context.
 * AX_SOCK_SMP_TODO: none of this file shares state; it is SMP safe by construction (all state is on the caller's stack/heap). */
#include <ax/user_range.h>
#include "sock_internal.h"
#include "sock_msg.h"

static void mcopy(void *d, const void *s, size_t n)
{
	uint8_t *dp = d;
	const uint8_t *sp = s;
	while (n--)
		*dp++ = *sp++;
}

static void mzero(void *d, size_t n)
{
	uint8_t *dp = d;
	while (n--)
		*dp++ = 0;
}

/* ---- flags ---- */

int ax_net_send_flags_check(unsigned flags)
{
	if (flags & AX_NET_MSG_FLAG_BAD)
		return -AX_EINVAL;
	if (flags & AX_MSG_OOB)
		return -AX_EOPNOTSUPP;      /* cut in stage 1 (D§10); LINUX accepts it on a stream, refuses it on a datagram */
	return 0;
}

int ax_net_recv_flags_check(unsigned flags)
{
	if (flags & AX_NET_MSG_FLAG_BAD)
		return -AX_EINVAL;
	/* MSG_OOB, MSG_WAITALL and MSG_TRUNC as an INPUT are not stage 1 (D§1.6, D§10): refuse loudly rather than ignore them,
	 * because a caller that asked for WAITALL would otherwise see short reads. LINUX accepts all three. */
	if (flags & (AX_MSG_OOB | AX_MSG_WAITALL | AX_MSG_TRUNC))
		return -AX_EOPNOTSUPP;
	return 0;
}

/* ---- msghdr ---- */

int ax_net_msg_copy_in(uint64_t umsg, struct ax_msghdr *kmsg)
{
	if (!ax_user_range_valid(umsg, sizeof *kmsg))
		return -AX_EFAULT;
	return ax_copy_from_user(kmsg, umsg, sizeof *kmsg);
}

int ax_net_msg_check(const struct ax_msghdr *k)
{
	/* msg_namelen is a signed int in the kernel (D§5.3): negative or above sizeof(sockaddr_storage) is EINVAL. */
	if (k->msg_namelen < 0 || k->msg_namelen > AX_NET_NAME_MAX)
		return -AX_EINVAL;
	/* LINUX: iovlen above UIO_MAXIOV is EMSGSIZE for sendmsg/recvmsg. */
	if (k->msg_iovlen > AX_NET_IOV_MAX)
		return -AX_EMSGSIZE;
	/* The cap first, so 2^40 is ENOBUFS and never reaches the range check. */
	if (k->msg_controllen > AX_NET_CMSG_MAX)
		return -AX_ENOBUFS;
	if (k->msg_controllen != 0) {
		if (!k->msg_control)
			return -AX_EFAULT;
		if (!ax_user_range_valid((uint64_t)(uintptr_t)k->msg_control, k->msg_controllen))
			return -AX_EFAULT;
	}
	return 0;
}

/* ---- iovec ---- */

int ax_net_iov_load(uint64_t uiov, uint64_t iovlen, struct ax_net_iovs *o)
{
	uint64_t total = 0;
	o->v = o->inl;
	o->n = 0;
	o->total = 0;
	o->heap = 0;
	if (iovlen > AX_NET_IOV_MAX)
		return -AX_EMSGSIZE;
	if (iovlen == 0)
		return 0;
	if (!ax_user_range_valid(uiov, iovlen * sizeof(struct ax_iovec)))
		return -AX_EFAULT;
	if (iovlen > AX_NET_IOV_INLINE) {
		o->v = ax_alloc(iovlen * sizeof(struct ax_iovec));
		if (!o->v) {
			o->v = o->inl;
			return -AX_ENOMEM;
		}
		o->heap = 1;
	}
	for (uint64_t i = 0; i < iovlen; i++) {
		struct ax_iovec e;
		int rc = ax_copy_from_user(&e, uiov + i * sizeof e, sizeof e);   /* each entry exactly once */
		if (rc < 0) {
			ax_net_iov_free(o);
			return rc;
		}
		/* iov_len above SSIZE_MAX is EINVAL BEFORE it is added; the sum is overflow checked at EVERY step. */
		if (e.iov_len > (uint64_t)AX_NET_SSIZE_MAX || total > (uint64_t)AX_NET_SSIZE_MAX - e.iov_len) {
			ax_net_iov_free(o);
			return -AX_EINVAL;
		}
		total += e.iov_len;
		o->v[i] = e;
		o->n = (uint32_t)(i + 1);
	}
	o->total = total;
	return 0;
}

void ax_net_iov_free(struct ax_net_iovs *o)
{
	if (o->heap)
		ax_free(o->v);
	o->v = o->inl;
	o->heap = 0;
	o->n = 0;
	o->total = 0;
}

/* One direction of data movement; dir 0 = user -> kernel (send), 1 = kernel -> user (recv). */
static int64_t iov_move(const struct ax_net_iovs *v, struct ax_net_iovcur *c, void *kbuf, size_t n, int dir)
{
	uint8_t *kp = kbuf;
	size_t moved = 0;
	while (moved < n && c->idx < v->n) {
		const struct ax_iovec *e = &v->v[c->idx];
		uint64_t left = e->iov_len - c->off;
		size_t k;
		int rc;
		if (left == 0) {
			c->idx++;
			c->off = 0;
			continue;
		}
		k = n - moved < left ? n - moved : (size_t)left;
		{
			uint64_t base = (uint64_t)(uintptr_t)e->iov_base + c->off;
			if (!ax_user_range_valid(base, k))
				rc = -AX_EFAULT;
			else if (dir == 0)
				rc = ax_copy_from_user(kp + moved, base, k);
			else
				rc = ax_copy_to_user(base, kp + moved, k);
		}
		if (rc < 0)
			return moved ? (int64_t)moved : rc;
		moved += k;
		c->off += k;
		if (c->off == e->iov_len) {
			c->idx++;
			c->off = 0;
		}
	}
	return (int64_t)moved;
}

int64_t ax_net_iov_read(const struct ax_net_iovs *v, struct ax_net_iovcur *c, void *kdst, size_t n)
{
	return iov_move(v, c, kdst, n, 0);
}

int64_t ax_net_iov_write(const struct ax_net_iovs *v, struct ax_net_iovcur *c, const void *ksrc, size_t n)
{
	return iov_move(v, c, (void *)(uintptr_t)ksrc, n, 1);
}

/* ---- name ---- */

int ax_net_name_load(uint64_t uname, int32_t namelen, struct ax_net_name *o)
{
	o->len = 0;
	if (uname == 0 || namelen <= 0)
		return 0;
	if (namelen > AX_NET_NAME_MAX)
		return -AX_EINVAL;
	if (!ax_user_range_valid(uname, (uint64_t)namelen))
		return -AX_EFAULT;
	if (ax_copy_from_user(o->b, uname, (size_t)namelen) < 0)
		return -AX_EFAULT;
	o->len = (uint32_t)namelen;
	return 0;
}

int ax_net_name_check(const struct ax_net_name *nm, int sock_type)
{
	uint16_t family;
	if (nm->len == 0)
		return 0;
	if (sock_type == AX_SOCK_STREAM)
		return -AX_EISCONN;
	if (nm->len < sizeof family)
		return -AX_EINVAL;
	mcopy(&family, nm->b, sizeof family);
	if (family != AX_AF_UNIX || nm->len == sizeof family)
		return -AX_EINVAL;
	/* No name is bound in stage 1, so every path resolves to nothing. NOT PROBED: an abstract name. */
	if (nm->b[sizeof family] == 0)
		return -AX_EINVAL;
	return -AX_ENOENT;
}

/* ---- control ---- */

int ax_net_ctl_load(uint64_t uctl, uint64_t len, uint8_t **out)
{
	uint8_t *buf;
	*out = NULL;
	if (len == 0)
		return 0;
	if (len > AX_NET_CMSG_MAX)
		return -AX_ENOBUFS;
	if (!uctl || !ax_user_range_valid(uctl, len))
		return -AX_EFAULT;
	buf = ax_alloc(len);
	if (!buf)
		return -AX_ENOMEM;
	if (ax_copy_from_user(buf, uctl, len) < 0) {
		ax_free(buf);
		return -AX_EFAULT;
	}
	*out = buf;
	return 0;
}

int ax_net_cmsg_validate(const uint8_t *ctl, uint64_t len, uint32_t *nfds)
{
	uint64_t off = 0, total = 0;
	*nfds = 0;
	while (len - off >= sizeof(struct ax_cmsghdr)) {
		struct ax_cmsghdr h;
		uint64_t dlen, step;
		mcopy(&h, ctl + off, sizeof h);
		/* cmsg_len 0, shorter than the header, or running past the buffer: EINVAL (all in 64 bit, no wrap). */
		if (h.cmsg_len < sizeof h || h.cmsg_len > len - off)
			return -AX_EINVAL;
		if (h.cmsg_level != AX_SOL_SOCKET || h.cmsg_type != AX_SCM_RIGHTS)
			return -AX_EINVAL;
		dlen = h.cmsg_len - sizeof h;
		if (dlen % 4)
			return -AX_EINVAL;
		total += dlen / 4;
		if (total > AX_SCM_MAX_FD)
			return -AX_EINVAL;
		step = AX_CMSG_ALIGN(h.cmsg_len);
		/* The last message may be shorter than its aligned size; any other step must fit. Always advances (>= 16). */
		if (step < h.cmsg_len || step > len - off)
			break;
		off += step;
	}
	*nfds = (uint32_t)total;
	return 0;
}

void ax_net_cmsg_build(uint8_t *kbuf, uint64_t kcap, uint64_t *used, int level, int type, const void *data, uint32_t dlen,
		       unsigned *flags)
{
	struct ax_cmsghdr h;
	uint64_t room = kcap - *used, cl, span;
	if (room < sizeof h) {
		*flags |= AX_MSG_CTRUNC;
		return;
	}
	cl = sizeof h + (uint64_t)dlen;
	if (cl > room) {
		*flags |= AX_MSG_CTRUNC;
		dlen = (uint32_t)(room - sizeof h);
		cl = room;
	}
	h.cmsg_len = cl;
	h.cmsg_level = level;
	h.cmsg_type = type;
	mcopy(kbuf + *used, &h, sizeof h);
	mcopy(kbuf + *used + sizeof h, data, dlen);
	span = AX_CMSG_ALIGN(cl);
	if (span > room)
		span = room;
	mzero(kbuf + *used + cl, span - cl);     /* padding is zero: no kernel bytes leak to user space */
	*used += span;
}
