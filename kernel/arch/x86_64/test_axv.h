/* SPDX-License-Identifier: GPL-3.0-only */
/* AXV-TEST serial marker helpers (format: docs/DECISIONS.md, 2026-11-28).
 * Self-contained: writes COM1 directly so tests work before ax/log.h exists.
 * Owner: L04-W13. UNVERIFIED until run in QEMU on a bootable kernel. */
#ifndef AX_ARCH_X86_64_TEST_AXV_H
#define AX_ARCH_X86_64_TEST_AXV_H

#include <stdint.h>
#include <ax/cpu.h>
#include <ax/exception.h>	/* ax_exception_set_hook (W03) */

struct axv_suite {
	const char *name;
	unsigned pass, fail, skip;
};

static inline void axv_putc(char c)
{
	while (!(inb(0x3F8 + 5) & 0x20))
		;
	outb(0x3F8, (uint8_t)c);
}

static inline void axv_puts(const char *s)
{
	while (*s)
		axv_putc(*s++);
}

static inline void axv_putu(unsigned v)
{
	char b[12];
	int i = 0;
	do { b[i++] = '0' + v % 10; v /= 10; } while (v);
	while (i)
		axv_putc(b[--i]);
}

static inline void axv_begin(struct axv_suite *s, const char *name)
{
	s->name = name; s->pass = s->fail = s->skip = 0;
	axv_puts("AXV-TEST BEGIN "); axv_puts(name); axv_puts("\n");
}

static inline void axv_result(struct axv_suite *s, const char *verdict,
			      const char *name)
{
	axv_puts("AXV-TEST "); axv_puts(verdict); axv_putc(' ');
	axv_puts(s->name); axv_putc('.'); axv_puts(name); axv_puts("\n");
}

static inline void axv_pass(struct axv_suite *s, const char *c) { s->pass++; axv_result(s, "PASS", c); }
static inline void axv_fail(struct axv_suite *s, const char *c) { s->fail++; axv_result(s, "FAIL", c); }
static inline void axv_skip(struct axv_suite *s, const char *c) { s->skip++; axv_result(s, "SKIP", c); }
static inline void axv_check(struct axv_suite *s, const char *c, int ok)
{
	if (ok) axv_pass(s, c); else axv_fail(s, c);
}

static inline void axv_end(struct axv_suite *s)
{
	axv_puts("AXV-TEST END "); axv_puts(s->name);
	axv_puts(" pass="); axv_putu(s->pass);
	axv_puts(" fail="); axv_putu(s->fail);
	axv_puts(" skip="); axv_putu(s->skip);
	axv_puts("\n");
}

/* Suites; each returns its fail count. Run via ax_arch_selftest(). */
unsigned axv_test_ist(void);    /* L04-W01 test_ist.c: live IDT/TSS IST wiring */
unsigned axv_test_fpu(void);    /* W05 test_fpu.c; needs ax_cpu_fpu_init() */
unsigned axv_test_lapic(void);
unsigned axv_test_ipi(void);   /* W05 test_ipi.c (T034); needs ax_ipi_init and a running LAPIC */
unsigned axv_test_delay(void);  /* needs axv_delay_precollect() before arch_init */
void axv_delay_precollect(void);
unsigned axv_test_pf(void);   /* needs mm (ax_aspace_*) and W03 pf.c */
unsigned axv_test_exceptions(void);
unsigned axv_test_spurious(void);
unsigned axv_test_timer(void);
unsigned axv_test_ioapic(void);

/* Entry for the harness: runs all suites, prints a final line, returns total fails. */
unsigned ax_arch_selftest(void);

#endif
