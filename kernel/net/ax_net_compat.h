/* SPDX-License-Identifier: GPL-3.0-only */
/* ax_net_compat.h - STOPGAP socket ABI for kernel/net (T033, S0, L10-W02). REMOVE when W04's socket ABI block is in
 * <ax/abi_types.h> (docs/SOCKET-ABI-PROPOSAL.md, branch agent/L10-W04-clean2 7072014e): the S6 slice owns the removal.
 *
 * Linux x86-64 values, copied from that proposal. This header includes <ax/abi_types.h> FIRST and then defines only
 * what is still missing: each constant has its own #ifndef, and the structs and helpers are compiled only when
 * abi_types.h does NOT already define AX_AF_UNIX (the real block defines the constants and the structs together, so
 * AX_AF_UNIX is the one sentinel for "the real ABI is here"). Nothing here can then clash with the real block.
 *
 * Gate (condition 4 of the S0 acceptance): this header must never reach a default kernel build. It refuses to compile
 * unless kernel/net/Makefile.inc enabled net (-DAX_NET_ENABLE=1) or a host test (-DAX_HOST_TEST) includes it. */
#ifndef AX_NET_COMPAT_H
#define AX_NET_COMPAT_H

#if !defined(AX_NET_ENABLE) && !defined(AX_HOST_TEST)
#error "kernel/net/ax_net_compat.h is inside the AX_NET_ENABLE gate: build with AX_NET_ENABLE=1 (kernel) or -DAX_HOST_TEST (host tests)"
#endif

#include <ax/abi_types.h>

#ifdef AX_AF_UNIX
#define AX_NET_COMPAT_REAL_ABI 1   /* the real ABI block is present: define no struct and no helper below */
#endif

#ifndef AX_AF_UNSPEC
#define AX_AF_UNSPEC 0
#endif
#ifndef AX_AF_UNIX
#define AX_AF_UNIX 1
#endif
#ifndef AX_AF_LOCAL
#define AX_AF_LOCAL 1
#endif

#ifndef AX_SOCK_STREAM
#define AX_SOCK_STREAM 1
#endif
#ifndef AX_SOCK_DGRAM
#define AX_SOCK_DGRAM 2
#endif
#ifndef AX_SOCK_SEQPACKET
#define AX_SOCK_SEQPACKET 5
#endif
#ifndef AX_SOCK_NONBLOCK
#define AX_SOCK_NONBLOCK AX_O_NONBLOCK
#endif
#ifndef AX_SOCK_CLOEXEC
#define AX_SOCK_CLOEXEC AX_O_CLOEXEC
#endif
#ifndef AX_SOCK_TYPE_MASK
#define AX_SOCK_TYPE_MASK 0xf
#endif

#ifndef AX_SOL_SOCKET
#define AX_SOL_SOCKET 1
#endif
#ifndef AX_SO_TYPE
#define AX_SO_TYPE 3
#endif
#ifndef AX_SO_ERROR
#define AX_SO_ERROR 4
#endif
#ifndef AX_SO_SNDBUF
#define AX_SO_SNDBUF 7
#endif
#ifndef AX_SO_RCVBUF
#define AX_SO_RCVBUF 8
#endif
#ifndef AX_SO_PASSCRED
#define AX_SO_PASSCRED 16
#endif
#ifndef AX_SO_PEERCRED
#define AX_SO_PEERCRED 17
#endif
#ifndef AX_SO_RCVTIMEO
#define AX_SO_RCVTIMEO 20
#endif
#ifndef AX_SO_SNDTIMEO
#define AX_SO_SNDTIMEO 21
#endif
#ifndef AX_SO_ACCEPTCONN
#define AX_SO_ACCEPTCONN 30
#endif
#ifndef AX_SO_PROTOCOL
#define AX_SO_PROTOCOL 38
#endif
#ifndef AX_SO_DOMAIN
#define AX_SO_DOMAIN 39
#endif

#ifndef AX_SCM_RIGHTS
#define AX_SCM_RIGHTS 1
#endif
#ifndef AX_SCM_CREDENTIALS
#define AX_SCM_CREDENTIALS 2
#endif

#ifndef AX_MSG_OOB
#define AX_MSG_OOB 0x1
#endif
#ifndef AX_MSG_PEEK
#define AX_MSG_PEEK 0x2
#endif
#ifndef AX_MSG_CTRUNC
#define AX_MSG_CTRUNC 0x8
#endif
#ifndef AX_MSG_TRUNC
#define AX_MSG_TRUNC 0x20
#endif
#ifndef AX_MSG_DONTWAIT
#define AX_MSG_DONTWAIT 0x40
#endif
#ifndef AX_MSG_WAITALL
#define AX_MSG_WAITALL 0x100
#endif
#ifndef AX_MSG_NOSIGNAL
#define AX_MSG_NOSIGNAL 0x4000
#endif
#ifndef AX_MSG_CMSG_CLOEXEC
#define AX_MSG_CMSG_CLOEXEC 0x40000000
#endif

#ifndef AX_SHUT_RD
#define AX_SHUT_RD 0
#endif
#ifndef AX_SHUT_WR
#define AX_SHUT_WR 1
#endif
#ifndef AX_SHUT_RDWR
#define AX_SHUT_RDWR 2
#endif

#ifndef AX_NET_COMPAT_REAL_ABI

typedef uint32_t ax_socklen_t;
typedef uint16_t ax_sa_family_t;

#define AX_UNIX_PATH_MAX 108
struct ax_sockaddr_un {
	ax_sa_family_t sun_family;
	char sun_path[AX_UNIX_PATH_MAX];
};

/* sendmsg/recvmsg header, 56 bytes (kernel x86-64 layout). msg_namelen is SIGNED on purpose (D§5.2). */
struct ax_msghdr {
	void *msg_name;
	int32_t msg_namelen;
	int32_t __pad0;
	struct ax_iovec *msg_iov;
	uint64_t msg_iovlen;
	void *msg_control;
	uint64_t msg_controllen;
	int32_t msg_flags;
	int32_t __pad1;
};

/* Control message header, 16 bytes, followed by cmsg data aligned to 8. */
struct ax_cmsghdr {
	uint64_t cmsg_len;
	int32_t cmsg_level;
	int32_t cmsg_type;
};

/* SO_PEERCRED payload, 12 bytes. */
struct ax_ucred {
	int32_t pid;
	uint32_t uid;
	uint32_t gid;
};

#define AX_CMSG_ALIGN(len) (((uint64_t)(len) + sizeof(uint64_t) - 1) & ~(sizeof(uint64_t) - 1))
#define AX_CMSG_DATA(cmsg) ((unsigned char *)((struct ax_cmsghdr *)(cmsg) + 1))
#define AX_CMSG_SPACE(len) (AX_CMSG_ALIGN(sizeof(struct ax_cmsghdr)) + AX_CMSG_ALIGN(len))
#define AX_CMSG_LEN(len) (AX_CMSG_ALIGN(sizeof(struct ax_cmsghdr)) + (uint64_t)(len))

_Static_assert(sizeof(struct ax_sockaddr_un) == 110, "ax_sockaddr_un size");
_Static_assert(sizeof(struct ax_msghdr) == 56, "ax_msghdr size");
_Static_assert(sizeof(struct ax_cmsghdr) == 16, "ax_cmsghdr size");
_Static_assert(sizeof(struct ax_ucred) == 12, "ax_ucred size");
_Static_assert((__typeof__(((struct ax_msghdr *)0)->msg_namelen))-1 < 0, "ax_msghdr.msg_namelen must be signed (D5.2)");
_Static_assert(__builtin_offsetof(struct ax_msghdr, msg_flags) == 48, "ax_msghdr.msg_flags offset");

#endif /* !AX_NET_COMPAT_REAL_ABI */

#endif /* AX_NET_COMPAT_H */
