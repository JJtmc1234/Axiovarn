/* SPDX-License-Identifier: MIT */
// AXT-SRC:
// Checks the axtest.h constructor made this process non-dumpable (no real fault).
#include "axtest.h"
AXT_TEST(nodump) {
#ifdef __linux__
	AXT_ASSERT_EQ(prctl(PR_GET_DUMPABLE), 0);
#else
	AXT_SKIP("non-linux host");
#endif
}
AXT_SUITE(axtest_nodump, nodump)
