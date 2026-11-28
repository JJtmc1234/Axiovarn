/* SPDX-License-Identifier: MIT */
// AXT-SRC:
// AXT-EXPECT-FAIL: harness check, must exit nonzero with a FAIL marker
#include "axtest.h"
AXT_TEST(ok) { AXT_ASSERT(1); }
AXT_TEST(bad) { AXT_ASSERT_EQ(1, 2); }
AXT_TEST(after_bad) { AXT_ASSERT_STR_EQ("x", "x"); }
AXT_SUITE(selftest_fail, ok, bad, after_bad)
