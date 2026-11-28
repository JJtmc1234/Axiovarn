/* Host shim for kernel/arch/x86_64/test_axv.h (W13): same markers, printed with stdio. */
#ifndef W08_HOST_TEST_AXV_H
#define W08_HOST_TEST_AXV_H
#include <stdio.h>
struct axv_suite { const char *name; unsigned pass, fail, skip; };
static inline void axv_begin(struct axv_suite *s, const char *n) { s->name = n; s->pass = s->fail = s->skip = 0; printf("AXV-TEST BEGIN %s\n", n); }
static inline void axv_pass(struct axv_suite *s, const char *c) { s->pass++; printf("AXV-TEST PASS %s.%s\n", s->name, c); }
static inline void axv_fail(struct axv_suite *s, const char *c) { s->fail++; printf("AXV-TEST FAIL %s.%s\n", s->name, c); }
static inline void axv_skip(struct axv_suite *s, const char *c) { s->skip++; printf("AXV-TEST SKIP %s.%s\n", s->name, c); }
static inline void axv_check(struct axv_suite *s, const char *c, int ok) { if (ok) axv_pass(s, c); else axv_fail(s, c); }
static inline void axv_end(struct axv_suite *s) { printf("AXV-TEST END %s pass=%u fail=%u skip=%u\n", s->name, s->pass, s->fail, s->skip); }
#endif
