/* SPDX-License-Identifier: MIT */
/* axtest.h - tiny host test framework for Axiovarn console units.
 * Prints the AXV-TEST markers from docs/DECISIONS.md:
 *   AXV-TEST BEGIN <suite>
 *   AXV-TEST PASS|FAIL|SKIP <suite>.<case>
 *   AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>
 * Output goes to stdout. Anything run with this header is "host tested only".
 *
 * Usage (one suite per file, tests/test_<unit>.c):
 *   // AXT-SRC: ../vt.c ../other.c      (sources, relative to tests/, to link)
 *   #include "axtest.h"
 *   AXT_TEST(basic) { AXT_ASSERT_EQ(1 + 1, 2); }
 *   AXT_TEST(later) { AXT_SKIP("not implemented"); }
 *   AXT_SUITE(vt, basic, later)
 *
 * AXT_SUITE defines main(); it returns nonzero if any case failed.
 * A failed assertion marks the case FAIL and aborts that case only; the
 * first failure's file:line and message go to stderr (not stdout).
 * Case and suite names must be identifiers (letters, digits, underscore).
 */
#ifndef AXTEST_H
#define AXTEST_H

#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#ifdef __linux__
/* Make every host test binary non-dumpable before main(): a crashing test must
 * not create a coredumpctl entry. ulimit -c 0 alone is not enough (systemd-
 * coredump ignores it for dumpable processes) and an exec wrapper cannot work
 * because execve resets the dumpable flag. */
__attribute__((constructor)) static void axt_nodump(void)
{
	prctl(PR_SET_DUMPABLE, 0);
}
#endif

enum { AXT_RES_PASS = 0, AXT_RES_FAIL = 1, AXT_RES_SKIP = 2 };

static jmp_buf axt_jmp;
static int axt_result;

typedef void (*axt_fn)(void);
struct axt_case { const char *name; axt_fn fn; };

#define AXT_TEST(name) static void axt_case_##name(void)

#define AXT__FAIL(...) do { \
	axt_result = AXT_RES_FAIL; \
	fprintf(stderr, "  %s:%d: ", __FILE__, __LINE__); \
	fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); \
	longjmp(axt_jmp, 1); } while (0)

#define AXT_ASSERT(cond) do { if (!(cond)) AXT__FAIL("assert failed: %s", #cond); } while (0)
#define AXT_FAIL(msg) AXT__FAIL("%s", (msg))
#define AXT_ASSERT_EQ(a, b) do { long long axt_a = (long long)(a), axt_b = (long long)(b); \
	if (axt_a != axt_b) AXT__FAIL("%s == %s failed: %lld vs %lld", #a, #b, axt_a, axt_b); } while (0)
#define AXT_ASSERT_STR_EQ(a, b) do { const char *axt_a = (a), *axt_b = (b); \
	if (!axt_a || !axt_b || strcmp(axt_a, axt_b)) \
		AXT__FAIL("%s == %s failed: \"%s\" vs \"%s\"", #a, #b, axt_a ? axt_a : "(null)", axt_b ? axt_b : "(null)"); } while (0)
#define AXT_ASSERT_MEM_EQ(a, b, n) do { if (memcmp((a), (b), (n))) AXT__FAIL("memcmp(%s, %s, %s) differs", #a, #b, #n); } while (0)
/* Mark the case SKIP with a reason (stderr) and leave it. */
#define AXT_SKIP(why) do { axt_result = AXT_RES_SKIP; \
	fprintf(stderr, "  skip: %s\n", (why)); longjmp(axt_jmp, 1); } while (0)

#define AXT__CASE(name) { #name, axt_case_##name },

/* Run one case. setjmp lives here, alone, so no caller local is live across
 * the longjmp (avoids -Wclobbered). Returns AXT_RES_*. */
static int axt_run_one(axt_fn fn)
{
	axt_result = AXT_RES_PASS;
	if (setjmp(axt_jmp) == 0)
		fn();
	return axt_result;
}

/* Run an array of cases; returns number of failures. */
static int axt_run(const char *suite, const struct axt_case *cases, size_t n)
{
	int pass = 0, fail = 0, skip = 0;
	printf("AXV-TEST BEGIN %s\n", suite);
	for (size_t i = 0; i < n; i++) {
		int r = axt_run_one(cases[i].fn);
		const char *tag = "PASS";
		if (r == AXT_RES_FAIL) { tag = "FAIL"; fail++; }
		else if (r == AXT_RES_SKIP) { tag = "SKIP"; skip++; }
		else pass++;
		printf("AXV-TEST %s %s.%s\n", tag, suite, cases[i].name);
	}
	printf("AXV-TEST END %s pass=%d fail=%d skip=%d\n", suite, pass, fail, skip);
	fflush(stdout);
	return fail;
}

/* Case list: AXT_SUITE(suite, case1, case2, ...) up to 32 cases. */
#define AXT__NARG(...) AXT__NARG_(__VA_ARGS__, \
	32,31,30,29,28,27,26,25,24,23,22,21,20,19,18,17,16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0)
#define AXT__NARG_(_1,_2,_3,_4,_5,_6,_7,_8,_9,_10,_11,_12,_13,_14,_15,_16,_17,_18,_19,_20,_21,_22,_23,_24,_25,_26,_27,_28,_29,_30,_31,_32,N,...) N
#define AXT__CAT(a, b) AXT__CAT_(a, b)
#define AXT__CAT_(a, b) a##b
#define AXT__MAP(m, ...) AXT__CAT(AXT__MAP_, AXT__NARG(__VA_ARGS__))(m, __VA_ARGS__)
#define AXT__MAP_1(m, x) m(x)
#define AXT__MAP_2(m, x, ...) m(x) AXT__MAP_1(m, __VA_ARGS__)
#define AXT__MAP_3(m, x, ...) m(x) AXT__MAP_2(m, __VA_ARGS__)
#define AXT__MAP_4(m, x, ...) m(x) AXT__MAP_3(m, __VA_ARGS__)
#define AXT__MAP_5(m, x, ...) m(x) AXT__MAP_4(m, __VA_ARGS__)
#define AXT__MAP_6(m, x, ...) m(x) AXT__MAP_5(m, __VA_ARGS__)
#define AXT__MAP_7(m, x, ...) m(x) AXT__MAP_6(m, __VA_ARGS__)
#define AXT__MAP_8(m, x, ...) m(x) AXT__MAP_7(m, __VA_ARGS__)
#define AXT__MAP_9(m, x, ...) m(x) AXT__MAP_8(m, __VA_ARGS__)
#define AXT__MAP_10(m, x, ...) m(x) AXT__MAP_9(m, __VA_ARGS__)
#define AXT__MAP_11(m, x, ...) m(x) AXT__MAP_10(m, __VA_ARGS__)
#define AXT__MAP_12(m, x, ...) m(x) AXT__MAP_11(m, __VA_ARGS__)
#define AXT__MAP_13(m, x, ...) m(x) AXT__MAP_12(m, __VA_ARGS__)
#define AXT__MAP_14(m, x, ...) m(x) AXT__MAP_13(m, __VA_ARGS__)
#define AXT__MAP_15(m, x, ...) m(x) AXT__MAP_14(m, __VA_ARGS__)
#define AXT__MAP_16(m, x, ...) m(x) AXT__MAP_15(m, __VA_ARGS__)
#define AXT__MAP_17(m, x, ...) m(x) AXT__MAP_16(m, __VA_ARGS__)
#define AXT__MAP_18(m, x, ...) m(x) AXT__MAP_17(m, __VA_ARGS__)
#define AXT__MAP_19(m, x, ...) m(x) AXT__MAP_18(m, __VA_ARGS__)
#define AXT__MAP_20(m, x, ...) m(x) AXT__MAP_19(m, __VA_ARGS__)
#define AXT__MAP_21(m, x, ...) m(x) AXT__MAP_20(m, __VA_ARGS__)
#define AXT__MAP_22(m, x, ...) m(x) AXT__MAP_21(m, __VA_ARGS__)
#define AXT__MAP_23(m, x, ...) m(x) AXT__MAP_22(m, __VA_ARGS__)
#define AXT__MAP_24(m, x, ...) m(x) AXT__MAP_23(m, __VA_ARGS__)
#define AXT__MAP_25(m, x, ...) m(x) AXT__MAP_24(m, __VA_ARGS__)
#define AXT__MAP_26(m, x, ...) m(x) AXT__MAP_25(m, __VA_ARGS__)
#define AXT__MAP_27(m, x, ...) m(x) AXT__MAP_26(m, __VA_ARGS__)
#define AXT__MAP_28(m, x, ...) m(x) AXT__MAP_27(m, __VA_ARGS__)
#define AXT__MAP_29(m, x, ...) m(x) AXT__MAP_28(m, __VA_ARGS__)
#define AXT__MAP_30(m, x, ...) m(x) AXT__MAP_29(m, __VA_ARGS__)
#define AXT__MAP_31(m, x, ...) m(x) AXT__MAP_30(m, __VA_ARGS__)
#define AXT__MAP_32(m, x, ...) m(x) AXT__MAP_31(m, __VA_ARGS__)

#define AXT_SUITE(suite, ...) \
	int main(void) { \
		static const struct axt_case cases[] = { AXT__MAP(AXT__CASE, __VA_ARGS__) }; \
		return axt_run(#suite, cases, sizeof cases / sizeof cases[0]) ? 1 : 0; }

#endif
