// SPDX-License-Identifier: MIT
/* Shared MOCK test helpers for the ACPI power slice (T031-A). Owner: L01-W04.
 * Every test that includes this prints "MOCK" in its banner: it exercises synthetic tables and a
 * recorded port layer, never real firmware or hardware. */
#ifndef APM_TEST_H
#define APM_TEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int apm_pass, apm_fail;

#define APM_BEGIN(name) printf("MOCK TEST %s (synthetic ACPI tables / recorded ports, not firmware, not hardware)\n", (name))
#define CHECK(c) do { if (c) { apm_pass++; } else { apm_fail++; \
	printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long _a = (unsigned long long)(a), _b = (unsigned long long)(b); \
	if (_a == _b) { apm_pass++; } else { apm_fail++; \
	printf("  FAIL %s:%d: %s == %s (got 0x%llx, want 0x%llx)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define APM_END() (printf("MOCK TEST result: %d checks passed, %d failed\n", apm_pass, apm_fail), apm_fail ? 1 : 0)

/* Exact-size heap copy. Hand this to the code under test instead of the builder's scratch buffer:
 * ASan then flags any read past the length the table claims (or the length the test passed). */
static inline unsigned char *apm_exact_copy(const unsigned char *p, size_t len)
{
	unsigned char *c = malloc(len ? len : 1);

	if (!c)
		abort();
	if (len)
		memcpy(c, p, len);
	return c;
}

/* Sum of all bytes mod 256 (ACPI tables must sum to 0). */
static inline unsigned char apm_sum8(const unsigned char *p, size_t len)
{
	unsigned char s = 0;

	while (len--)
		s = (unsigned char)(s + *p++);
	return s;
}
#endif
