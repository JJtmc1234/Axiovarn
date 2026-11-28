/* SPDX-License-Identifier: MIT */
/*
 * axv_test.h - AXV-TEST serial markers for Axiovarn boot tests.
 *
 * Freestanding, header-only, no libc, no other includes. Writes to COM1
 * (0x3F8) on x86 with port I/O. Format (see T004-PLAN, agreed with L07):
 *
 *   AXV-TEST BEGIN <suite>
 *   AXV-TEST PASS <suite>.<case>
 *   AXV-TEST FAIL <suite>.<case> <reason>
 *   AXV-TEST SKIP <suite>.<case> <reason>
 *   AXV-TEST END <suite> pass=<n> fail=<n> skip=<n>
 *
 * Every marker is a full line starting at column 0, ended with "\n".
 * Names are sanitized: anything outside [A-Za-z0-9_.-] becomes '_'.
 * Reasons are one line: control characters become ' '.
 *
 * Overrides (define before including):
 *   AXV_TEST_PUTC(c)      replace the output primitive (host unit tests)
 *   AXV_TEST_COM1_BASE    UART base port, default 0x3F8
 *   AXV_TEST_NO_UART_INIT skip 8N1/115200 setup in axv_test_begin
 *   AXV_TEST_SPIN_LIMIT   max THR-empty polls per byte, default 100000
 */
#ifndef AXV_TEST_H
#define AXV_TEST_H

#ifndef AXV_TEST_COM1_BASE
#define AXV_TEST_COM1_BASE 0x3F8
#endif
#ifndef AXV_TEST_SPIN_LIMIT
#define AXV_TEST_SPIN_LIMIT 100000
#endif

typedef struct axv_test_ctx {
    const char *suite;
    unsigned long pass, fail, skip;
} axv_test_ctx;

#ifdef AXV_TEST_PUTC
#define AXV_TEST__CUSTOM_PUTC 1
#elif defined(__STDC_HOSTED__) && __STDC_HOSTED__
/* Hosted (non -ffreestanding) build without a putc: the default port I/O
 * (outb/inb on COM1) raises SIGSEGV in userspace. Kernel/guest builds are
 * -ffreestanding (__STDC_HOSTED__ == 0) and are not affected. */
#error "axv_test.h: host build needs -DAXV_TEST_PUTC=putchar (port I/O faults in userspace); guests must build with -ffreestanding"
#endif
#if defined(__x86_64__) || defined(__i386__)
#define AXV_TEST__X86 1
static inline void axv_test__outb(unsigned short port, unsigned char v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port) : "memory");
}
static inline unsigned char axv_test__inb(unsigned short port)
{
    unsigned char v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port) : "memory");
    return v;
}
#ifndef AXV_TEST_PUTC
static inline void axv_test__putc(char c)
{
    /* Bounded wait for THR empty (LSR bit 5) so a dead UART cannot hang us. */
    unsigned long n = AXV_TEST_SPIN_LIMIT;
    while (n-- && !(axv_test__inb(AXV_TEST_COM1_BASE + 5) & 0x20))
        ;
    axv_test__outb(AXV_TEST_COM1_BASE, (unsigned char)c);
}
#define AXV_TEST_PUTC(c) axv_test__putc(c)
#endif
#elif !defined(AXV_TEST_PUTC)
#error "axv_test.h: no serial primitive for this arch; define AXV_TEST_PUTC"
#endif

/* 1 only when our own last byte was '\n'; 0 = unknown, so markers resync. */
static int axv_test__bol;
static inline void axv_test__out(char c)
{
    AXV_TEST_PUTC(c);
    axv_test__bol = (c == '\n');
}
/* Call after printing anything else to the serial port without a final
 * newline; the next marker will then start with a newline. */
static inline void axv_test_dirty(void) { axv_test__bol = 0; }
static inline void axv_test__start(void)
{
    if (!axv_test__bol)
        axv_test__out('\n');
}

static inline void axv_test__puts(const char *s)
{
    while (*s)
        axv_test__out(*s++);
}

/* Name token: sanitized, never empty. */
static inline void axv_test__name(const char *s)
{
    int any = 0;
    for (; s && *s; s++) {
        char c = *s;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        axv_test__out(ok ? c : '_');
        any = 1;
    }
    if (!any)
        axv_test__out('_');
}

static inline void axv_test__reason(const char *s)
{
    if (!s || !*s)
        s = "no-reason";
    for (; *s; s++)
        axv_test__out(((unsigned char)*s < 0x20 || *s == 0x7f) ? ' ' : *s);
}

static inline void axv_test__num(unsigned long v)
{
    char buf[24];
    int i = 0;
    do {
        buf[i++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (i)
        axv_test__out(buf[--i]);
}

static inline void axv_test__line_case(const axv_test_ctx *t, const char *verb,
                                       const char *c, const char *reason)
{
    axv_test__start();
    axv_test__puts("AXV-TEST ");
    axv_test__puts(verb);
    axv_test__out(' ');
    axv_test__name(t->suite);
    axv_test__out('.');
    axv_test__name(c);
    if (reason) {
        axv_test__out(' ');
        axv_test__reason(reason);
    }
    axv_test__out('\n');
}

/* Start a suite. Initializes COM1 unless AXV_TEST_NO_UART_INIT. */
static inline void axv_test_begin(axv_test_ctx *t, const char *suite)
{
    t->suite = suite;
    t->pass = t->fail = t->skip = 0;
#if !defined(AXV_TEST_NO_UART_INIT) && !defined(AXV_TEST__CUSTOM_PUTC) && \
    defined(AXV_TEST__X86)
    axv_test__outb(AXV_TEST_COM1_BASE + 1, 0x00); /* IRQs off */
    axv_test__outb(AXV_TEST_COM1_BASE + 3, 0x80); /* DLAB */
    axv_test__outb(AXV_TEST_COM1_BASE + 0, 0x01); /* 115200 */
    axv_test__outb(AXV_TEST_COM1_BASE + 1, 0x00);
    axv_test__outb(AXV_TEST_COM1_BASE + 3, 0x03); /* 8N1 */
    axv_test__outb(AXV_TEST_COM1_BASE + 2, 0xC7); /* FIFO on */
    axv_test__outb(AXV_TEST_COM1_BASE + 4, 0x03); /* DTR|RTS */
#endif
    axv_test__start();
    axv_test__puts("AXV-TEST BEGIN ");
    axv_test__name(suite);
    axv_test__out('\n');
}

static inline void axv_test_pass(axv_test_ctx *t, const char *c)
{
    t->pass++;
    axv_test__line_case(t, "PASS", c, 0);
}
static inline void axv_test_fail(axv_test_ctx *t, const char *c, const char *why)
{
    t->fail++;
    axv_test__line_case(t, "FAIL", c, why ? why : "no-reason");
}
static inline void axv_test_skip(axv_test_ctx *t, const char *c, const char *why)
{
    t->skip++;
    axv_test__line_case(t, "SKIP", c, why ? why : "no-reason");
}

/* Finish the suite. Returns 0 if fail==0, else 1 (never fakes a pass). */
static inline int axv_test_end(axv_test_ctx *t)
{
    axv_test__start();
    axv_test__puts("AXV-TEST END ");
    axv_test__name(t->suite);
    axv_test__puts(" pass=");
    axv_test__num(t->pass);
    axv_test__puts(" fail=");
    axv_test__num(t->fail);
    axv_test__puts(" skip=");
    axv_test__num(t->skip);
    axv_test__out('\n');
    return t->fail ? 1 : 0;
}

/* Check helper: records PASS if cond, else FAIL with the stringified cond. */
#define AXV_CHECK(t, name, cond)                                          \
    do {                                                                  \
        if (cond) axv_test_pass((t), (name));                             \
        else axv_test_fail((t), (name), "check failed: " #cond);          \
    } while (0)

#endif /* AXV_TEST_H */
