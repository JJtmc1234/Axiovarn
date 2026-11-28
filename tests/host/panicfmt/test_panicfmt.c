/* SPDX-License-Identifier: MIT */
/* Host test for kernel/arch/x86_64/panic_fmt.h. Expected strings are hand-written. Host-tested, not QEMU-verified here. */
#include <stdio.h>
#include <string.h>
#include "../../../kernel/arch/x86_64/panic_fmt.h"

static char out[512]; static int n;
static void put(char c) { if (n < (int)sizeof out - 1) out[n++] = c; out[n] = 0; }
static void fmt(const char *f, ...) { n = 0; out[0] = 0; va_list ap; va_start(ap, f); ax_pfmt_vformat(put, f, ap); va_end(ap); }
static int fails;
#define EXPECT(expect, ...) do { fmt(__VA_ARGS__); if (strcmp(out, expect)) { printf("AXV-TEST FAIL panicfmt line %d: got \"%s\" want \"%s\"\n", __LINE__, out, expect); fails++; } } while (0)

int main(void)
{
	EXPECT("a 42 b", "a %d b", 42);
	EXPECT("-7", "%d", -7);
	EXPECT("-9223372036854775808", "%ld", (long)(-9223372036854775807L - 1));
	EXPECT("0x2a", "%#x", 42u);
	EXPECT("0", "%#x", 0u);                       /* zero prints plain */
	EXPECT("0X2A", "%#X", 42u);
	EXPECT("2A", "%X", 42u);
	EXPECT("52", "%o", 42u);
	EXPECT("052", "%#o", 42u);
	EXPECT("   42", "%5d", 42);
	EXPECT("42   |", "%-5d|", 42);
	EXPECT("00042", "%05d", 42);
	EXPECT("-0042", "%05d", -42);
	EXPECT("0x002a", "%#06x", 42u);
	EXPECT("  0x2a", "%#6x", 42u);
	EXPECT("   ab", "%5s", "ab");
	EXPECT("ab   |", "%-5s|", "ab");
	EXPECT("(null)", "%s", (const char *)0);
	EXPECT("  c", "%3c", 'c');
	EXPECT("123", "%i", 123);
	EXPECT("4294967295", "%u", 0xffffffffu);
	EXPECT("18446744073709551615", "%lu", ~0UL);
	EXPECT("ffffffffffffffff", "%zx", ~(size_t)0);
	EXPECT("ff", "%llx", 0xffULL);
	EXPECT("0x0000000000001000", "%p", (void *)0x1000);
	EXPECT("100%", "100%%");
	EXPECT("a\r\nb", "a\nb");
	/* the bug class: a `%#x` followed by `%s` must consume the integer as an integer */
	EXPECT("0x10 hello", "%#x %s", 16u, "hello");
	EXPECT("0x10 hello", "%#x %s", 16u, "hello");
	EXPECT("10 hello 5", "%X %s %o", 16u, "hello", 5u);
	/* unknown specs print literally and consume nothing: %s after %q still gets its own argument */
	EXPECT("%q hi", "%q %s", "hi");
	EXPECT("%#q hi", "%#q %s", "hi");
	EXPECT("%5 hi", "%5 %s", "hi");
	EXPECT("%*d hi", "%*d %s", "hi");              /* '*' width unsupported: literal, nothing consumed */
	EXPECT("x%", "x%");                            /* trailing lone % */
	EXPECT("x%5", "x%5");
	printf("AXV-TEST %s panicfmt (host)\n", fails ? "FAIL" : "PASS");
	return fails != 0;
}
