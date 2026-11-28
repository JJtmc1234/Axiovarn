/* SPDX-License-Identifier: MIT */
/* In-kernel (QEMU) variant of host/t.h: same T_CHECK/T_SKIP/t_begin/t_end API, same AXV-TEST marker format
 * (docs/DECISIONS.md), output through printk. A case passes only if its condition held. */
#ifndef T008_TQ_H
#define T008_TQ_H
#include <ax/printk.h>
#define printf printk
static int t_pass, t_fail, t_skip;
static const char *t_suite;
static void t_begin(const char *s) { t_suite = s; t_pass = t_fail = t_skip = 0; printk("AXV-TEST BEGIN %s\n", s); }
#define T_CHECK(name, cond) do { \
	if (cond) { t_pass++; printk("AXV-TEST PASS %s.%s\n", t_suite, name); } \
	else { t_fail++; printk("AXV-TEST FAIL %s.%s check failed: %s (line %d)\n", t_suite, name, #cond, __LINE__); } } while (0)
#define T_SKIP(name, why) do { t_skip++; printk("AXV-TEST SKIP %s.%s %s\n", t_suite, name, why); } while (0)
static int t_end(void) { printk("AXV-TEST END %s pass=%d fail=%d skip=%d\n", t_suite, t_pass, t_fail, t_skip); return t_fail ? 1 : 0; }
#endif
