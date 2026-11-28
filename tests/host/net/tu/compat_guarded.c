/* SPDX-License-Identifier: MIT */
/* compat_guarded.c - ax_net_compat.h must define nothing that <ax/abi_types.h> already defines.
 * Built twice: with tests/host/net/fake_abi first on the include path (the "real ABI is present" case: its AX_AF_UNIX is 77
 * and its struct ax_msghdr is 8 bytes), and with the real include path. EXPECT_FAKE / EXPECT_REAL select the expectation. */
#define AX_HOST_TEST 1
#include "ax_net_compat.h"
#ifdef EXPECT_FAKE
_Static_assert(AX_AF_UNIX == 77, "the fake ABI's AX_AF_UNIX must win over the stopgap");
_Static_assert(sizeof(struct ax_msghdr) == 8, "the fake ABI's struct ax_msghdr must be the one in use");
#endif
#ifdef EXPECT_REAL
_Static_assert(AX_AF_UNIX == 1, "without the real ABI the stopgap provides AX_AF_UNIX == 1");
_Static_assert(sizeof(struct ax_msghdr) == 56, "without the real ABI the stopgap provides the 56 byte struct");
#endif
int compat_guarded_marker;
