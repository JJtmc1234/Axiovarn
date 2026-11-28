/* SPDX-License-Identifier: MIT */
/* AXV-TEST serial marker helpers (format: docs/DECISIONS.md).
 * Output goes through stdout, which is the console in Axiovarn. */
#ifndef AXV_TEST_H
#define AXV_TEST_H
#include <stdio.h>
static int axv_pass, axv_fail, axv_skip;
static const char *axv_suite;
static void axv_begin(const char *s) { axv_suite = s; printf("AXV-TEST BEGIN %s\n", s); fflush(stdout); }
/* CHECK evaluates cond for real; PASS only if it is true. */
#define AXV_CHECK(name, cond) do { \
	if (cond) { axv_pass++; printf("AXV-TEST PASS %s.%s\n", axv_suite, name); } \
	else { axv_fail++; printf("AXV-TEST FAIL %s.%s\n", axv_suite, name); } \
	fflush(stdout); } while (0)
#define AXV_SKIP(name) do { axv_skip++; printf("AXV-TEST SKIP %s.%s\n", axv_suite, name); } while (0)
static int axv_end(void) {
	printf("AXV-TEST END %s pass=%d fail=%d skip=%d\n", axv_suite, axv_pass, axv_fail, axv_skip);
	fflush(stdout);
	return axv_fail ? 1 : 0;
}
#endif
