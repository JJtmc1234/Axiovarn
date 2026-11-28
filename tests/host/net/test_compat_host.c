/* SPDX-License-Identifier: MIT */
/* test_compat_host.c - the stopgap ABI of kernel/net/ax_net_compat.h against the HOST's Linux headers (T033, S0).
 * HOST-MODEL: the host's <sys/socket.h> is the oracle for the numbers (same source as W04's ABI cross-check).
 * Every mismatch is a compile error (_Static_assert); the runtime part compares the cmsg length arithmetic. */
#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include "net_host.h"
#include "ax_net_compat.h"

#define SAME(axn, hostn) _Static_assert((long long)(axn) == (long long)(hostn), #axn " differs from host " #hostn)
SAME(AX_AF_UNSPEC, AF_UNSPEC); SAME(AX_AF_UNIX, AF_UNIX); SAME(AX_AF_LOCAL, AF_LOCAL);
SAME(AX_SOCK_STREAM, SOCK_STREAM); SAME(AX_SOCK_DGRAM, SOCK_DGRAM); SAME(AX_SOCK_SEQPACKET, SOCK_SEQPACKET);
SAME(AX_SOCK_NONBLOCK, SOCK_NONBLOCK); SAME(AX_SOCK_CLOEXEC, SOCK_CLOEXEC);
_Static_assert(AX_SOCK_TYPE_MASK == 0xf, "SOCK_TYPE_MASK is the kernel's 0xf");
SAME(AX_SOL_SOCKET, SOL_SOCKET);
SAME(AX_SO_TYPE, SO_TYPE); SAME(AX_SO_ERROR, SO_ERROR); SAME(AX_SO_SNDBUF, SO_SNDBUF); SAME(AX_SO_RCVBUF, SO_RCVBUF);
SAME(AX_SO_PASSCRED, SO_PASSCRED); SAME(AX_SO_PEERCRED, SO_PEERCRED); SAME(AX_SO_ACCEPTCONN, SO_ACCEPTCONN);
SAME(AX_SO_PROTOCOL, SO_PROTOCOL); SAME(AX_SO_DOMAIN, SO_DOMAIN);
SAME(AX_SO_RCVTIMEO, SO_RCVTIMEO_OLD); SAME(AX_SO_SNDTIMEO, SO_SNDTIMEO_OLD);
SAME(AX_SCM_RIGHTS, SCM_RIGHTS); SAME(AX_SCM_CREDENTIALS, SCM_CREDENTIALS);
SAME(AX_MSG_OOB, MSG_OOB); SAME(AX_MSG_PEEK, MSG_PEEK); SAME(AX_MSG_CTRUNC, MSG_CTRUNC); SAME(AX_MSG_TRUNC, MSG_TRUNC);
SAME(AX_MSG_DONTWAIT, MSG_DONTWAIT); SAME(AX_MSG_WAITALL, MSG_WAITALL); SAME(AX_MSG_NOSIGNAL, MSG_NOSIGNAL);
SAME(AX_MSG_CMSG_CLOEXEC, MSG_CMSG_CLOEXEC);
SAME(AX_SHUT_RD, SHUT_RD); SAME(AX_SHUT_WR, SHUT_WR); SAME(AX_SHUT_RDWR, SHUT_RDWR);

SAME(sizeof(struct ax_msghdr), sizeof(struct msghdr));
SAME(offsetof(struct ax_msghdr, msg_name), offsetof(struct msghdr, msg_name));
SAME(offsetof(struct ax_msghdr, msg_namelen), offsetof(struct msghdr, msg_namelen));
SAME(offsetof(struct ax_msghdr, msg_iov), offsetof(struct msghdr, msg_iov));
SAME(offsetof(struct ax_msghdr, msg_iovlen), offsetof(struct msghdr, msg_iovlen));
SAME(offsetof(struct ax_msghdr, msg_control), offsetof(struct msghdr, msg_control));
SAME(offsetof(struct ax_msghdr, msg_controllen), offsetof(struct msghdr, msg_controllen));
SAME(offsetof(struct ax_msghdr, msg_flags), offsetof(struct msghdr, msg_flags));
SAME(sizeof(struct ax_cmsghdr), sizeof(struct cmsghdr));
SAME(offsetof(struct ax_cmsghdr, cmsg_level), offsetof(struct cmsghdr, cmsg_level));
SAME(offsetof(struct ax_cmsghdr, cmsg_type), offsetof(struct cmsghdr, cmsg_type));
SAME(sizeof(struct ax_ucred), sizeof(struct ucred));
SAME(offsetof(struct ax_ucred, uid), offsetof(struct ucred, uid));
SAME(offsetof(struct ax_ucred, gid), offsetof(struct ucred, gid));
SAME(sizeof(struct ax_sockaddr_un), sizeof(struct sockaddr_un));
SAME(offsetof(struct ax_sockaddr_un, sun_path), offsetof(struct sockaddr_un, sun_path));
SAME(sizeof(ax_socklen_t), sizeof(socklen_t));

int compat_host_run(void)
{
	int bad = 0;
	for (unsigned n = 0; n <= 64; n++) {
		if (AX_CMSG_SPACE(n) != CMSG_SPACE(n)) bad++;
		if (AX_CMSG_LEN(n) != CMSG_LEN(n)) bad++;
	}
	NET_EQ("compat_values_static_asserts_compiled", 1, 1);   /* reaching this line means every _Static_assert above held */
	NET_EQ("cmsg_space_len_match_host_0_to_64", bad, 0);
	return bad;
}
