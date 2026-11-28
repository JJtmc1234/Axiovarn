/* SPDX-License-Identifier: MIT */
/* Stand-in for a future <ax/abi_types.h> that already carries the socket ABI block (test fixture for compat_guarded.c). It
 * defines the sentinel AX_AF_UNIX (deliberately with a different value) and the structs; the real kernel/include/ax/syscall.h
 * is not needed by the fixture, so it includes the real abi_types.h for ax_iovec and the O_ flags first. */
#ifndef FAKE_ABI_TYPES_H
#define FAKE_ABI_TYPES_H
#include "../../../../../kernel/include/ax/abi_types.h"
#define AX_AF_UNIX 77
struct ax_msghdr { int32_t fake; int32_t fake2; };
struct ax_cmsghdr { int32_t fake; };
struct ax_ucred { int32_t fake; };
typedef uint32_t ax_socklen_t;
typedef uint16_t ax_sa_family_t;
struct ax_sockaddr_un { int32_t fake; };
#define AX_UNIX_PATH_MAX 1
#define AX_CMSG_ALIGN(len) (len)
#define AX_CMSG_DATA(cmsg) ((unsigned char *)(cmsg))
#define AX_CMSG_SPACE(len) (len)
#define AX_CMSG_LEN(len) (len)
#endif
