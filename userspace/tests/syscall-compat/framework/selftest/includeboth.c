/* SPDX-License-Identifier: MIT */
/* Proof that axt.h, <ax/abi_types.h> and axt_linux.h can all be included, in any order, under
 * -Werror without redefinitions. Uses names from abi_types.h and from the stopgap header. */
#include <ax/abi_types.h>
#include "axt_linux.h"
#include "axt.h"
#include "axt_linux.h"
AXT_TEST(include_both) {
    struct ax_pollfd p = { 0, AX_POLLIN, 0 };
    ax_fd_set fs; struct ax_rlimit rl;
    AXT_EXPECT_EQ(sizeof p, 8);
    AXT_EXPECT_EQ(AX_CLOCK_MONOTONIC, 1);
    AXT_EXPECT_EQ(AX_FUTEX_WAKE, 1);
    AXT_EXPECT_EQ(sizeof fs.fds_bits[0] * 16, 128);
    AXT_EXPECT_EQ(sizeof rl, 16);
}
