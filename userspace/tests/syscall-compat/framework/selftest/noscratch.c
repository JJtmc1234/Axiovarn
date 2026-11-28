/* SPDX-License-Identifier: MIT */
/* Built with -DAXT_NO_SCRATCH: no scratch dirs, scratch tests skip, axt_path() is ENOSYS. */
#include "axt.h"
#ifndef AXT_NO_SCRATCH
#error "build with -DAXT_NO_SCRATCH"
#endif
AXT_TEST(plain_syscall) { AXT_EXPECT_TRUE(axt_syscall0(AX_SYS_getpid) > 0); }
AXT_TEST(needs_scratch_skips) { AXT_NEEDS_SCRATCH(); AXT_FAIL("must not run"); }
AXT_TEST(axt_path_is_enosys) { char p[64]; AXT_EXPECT_EQ(axt_path(p, sizeof p, "x"), -AX_ENOSYS); AXT_EXPECT_TRUE(axt_dir == 0); }
