/* SPDX-License-Identifier: MIT */
// AXT-SRC:
#include "axtest.h"
AXT_TEST(pass_eq) { AXT_ASSERT_EQ(2 + 2, 4); }
AXT_TEST(pass_str) { AXT_ASSERT_STR_EQ("a", "a"); }
AXT_TEST(pass_mem) { AXT_ASSERT_MEM_EQ("abc", "abc", 3); }
AXT_TEST(skipped) { AXT_SKIP("demonstrates skip"); }
AXT_SUITE(selftest, pass_eq, pass_str, pass_mem, skipped)
