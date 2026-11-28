/* SPDX-License-Identifier: MIT */
/* Tiny host-side test runner emitting AXV-TEST markers. Host-tested, not QEMU-verified. */
#ifndef AXTEST_H
#define AXTEST_H
#include <stdio.h>
#include "nocore.h"   /* constructor: non-dumpable before main (see nocore.h) */

struct axt_state { const char *suite; int pass, fail, skip; };
extern struct axt_state axt;

#define AXT_BEGIN(name) do { axt.suite = (name); axt.pass = axt.fail = axt.skip = 0; \
    printf("AXV-TEST BEGIN %s\n", axt.suite); } while (0)
#define AXT_END() do { printf("AXV-TEST END %s pass=%d fail=%d skip=%d\n", \
    axt.suite, axt.pass, axt.fail, axt.skip); } while (0)
#define AXT_SKIP(c) do { axt.skip++; printf("AXV-TEST SKIP %s.%s\n", axt.suite, (c)); } while (0)
/* One case: cond true => PASS, else FAIL with a diagnostic on stderr. */
#define AXT_CHECK(c, cond) do { \
    if (cond) { axt.pass++; printf("AXV-TEST PASS %s.%s\n", axt.suite, (c)); } \
    else { axt.fail++; printf("AXV-TEST FAIL %s.%s\n", axt.suite, (c)); \
           fprintf(stderr, "  %s:%d: failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define AXT_EQ(c, a, b) AXT_CHECK(c, (unsigned long long)(a) == (unsigned long long)(b))

int run_idt(void); int run_gdt(void); int run_madt(void); int run_irq(void); int run_ioapic(void);
#endif
