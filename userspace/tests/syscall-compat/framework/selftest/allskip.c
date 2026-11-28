/* SPDX-License-Identifier: MIT */
/* Every test skips: run-host.sh must FAIL this group unless AXT_ALLOW_ALL_SKIP=1. */
#include "axt.h"
AXT_TEST(skip_a) { AXT_SKIP("nothing implemented"); }
AXT_TEST(skip_b) { AXT_SKIP("nothing implemented"); }
