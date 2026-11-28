/* SPDX-License-Identifier: MIT */
/* MOCK test helpers. Every test prints MOCK in its header: it exercises a software model, not hardware. */
#ifndef AX_TESTS_FBTEST_H
#define AX_TESTS_FBTEST_H
#include <stdio.h>

static int fbt_fail, fbt_pass;

#define FBT_BEGIN(name) printf("MOCK TEST %s (fake PCI bus model, not hardware)\n", name)
#define CHECK(c) do { if (c) { fbt_pass++; } else { fbt_fail++; \
	printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long _a = (unsigned long long)(a), _b = (unsigned long long)(b); \
	if (_a == _b) { fbt_pass++; } else { fbt_fail++; \
	printf("  FAIL %s:%d: %s == %s (got 0x%llx, want 0x%llx)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define FBT_END() (printf("MOCK TEST result: %d checks passed, %d failed\n", fbt_pass, fbt_fail), fbt_fail ? 1 : 0)
#endif
