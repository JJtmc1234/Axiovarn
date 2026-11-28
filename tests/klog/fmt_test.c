/* SPDX-License-Identifier: MIT */
/* Host tests for kernel/log/klog_fmt.c flag/width/length handling (the %#x bug: an
 * unrecognised flag must not make a later %s read a non-pointer). HOST ONLY, NOT QEMU. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/prctl.h>
#include <ax/klog.h>

/* Never leave a core dump if a regression crashes this test. */
static void __attribute__((constructor)) no_core(void) { prctl(PR_SET_DUMPABLE, 0); }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define EQ(got, want) do { checks++; if (strcmp((got), (want))) { printf("FAIL %s:%d got \"%s\" want \"%s\"\n", __FILE__, __LINE__, (got), (want)); fails++; } } while (0)

static char b[256];

int main(void)
{
	int r;

	/* The reported bug: %#x then %s */
	r = ax_snprintk(b, sizeof b, "v=%#x name=%s", 255u, "hi");
	EQ(b, "v=0xff name=hi"); CHECK(r == 14);
	r = ax_snprintk(b, sizeof b, "%#lx|%#llx|%#zx", 0x1234ul, 0xabcdefull, (size_t)0x10);
	EQ(b, "0x1234|0xabcdef|0x10");
	EQ((ax_snprintk(b, sizeof b, "%#o", 8u), b), "010");
	EQ((ax_snprintk(b, sizeof b, "%#o", 0u), b), "0");
	EQ((ax_snprintk(b, sizeof b, "%#X", 0xbeefu), b), "0XBEEF");
	EQ((ax_snprintk(b, sizeof b, "%#x", 0u), b), "0");
	EQ((ax_snprintk(b, sizeof b, "%#08x|%#-8x|%#8x", 0x1fu, 0x1fu, 0x1fu), b), "0x00001f|0x1f    |    0x1f");
	EQ((ax_snprintk(b, sizeof b, "%#d %#u %#s %#c", 5, 6u, "s", 'c'), b), "5 6 s c");  /* '#' ignored */

	/* Unknown flag/spec: printed literally, NO argument consumed, later %s still right.
	 * Only one vararg is passed: consuming an int would read it as a pointer. */
	EQ((ax_snprintk(b, sizeof b, "%+d %s", "hi"), b), "%+d hi");
	EQ((ax_snprintk(b, sizeof b, "%.3d %s", "hi"), b), "%.3d hi");
	EQ((ax_snprintk(b, sizeof b, "%*d %s", "hi"), b), "%*d hi");
	EQ((ax_snprintk(b, sizeof b, "%hd %s", "hi"), b), "%hd hi");
	EQ((ax_snprintk(b, sizeof b, "%jd %s", "hi"), b), "%jd hi");
	EQ((ax_snprintk(b, sizeof b, "%q %s", "hi"), b), "%q hi");
	EQ((ax_snprintk(b, sizeof b, "%#q %s", "hi"), b), "%#q hi");

	/* Spec cut off by the end of the string */
	r = ax_snprintk(b, sizeof b, "end %#");  EQ(b, "end %#"); CHECK(r == 6);
	r = ax_snprintk(b, sizeof b, "end %");   EQ(b, "end %");  CHECK(r == 5);
	r = ax_snprintk(b, sizeof b, "end %#l"); EQ(b, "end %#l"); CHECK(r == 7);
	r = ax_snprintk(b, sizeof b, "%%|%5%");  CHECK(b[0] == '%');

	/* Truncation cutting the 0x prefix; return is the full length */
	r = ax_snprintk(b, 2, "%#x", 0xdeadu);  EQ(b, "0");  CHECK(r == 6);
	r = ax_snprintk(b, 3, "%#x", 0xdeadu);  EQ(b, "0x"); CHECK(r == 6);
	r = ax_snprintk(b, 1, "%#x", 0xdeadu);  EQ(b, "");   CHECK(r == 6);
	r = ax_snprintk(b, 0, "%#x", 0xdeadu);  CHECK(r == 6);
	{
		char big[300], want[200];
		memset(big, 'a', 126); big[126] = 0;     /* 126 chars + "0x" = cut at 127 */
		r = ax_snprintk(b, 128, "%s%#x", big, 0xbeefu);
		CHECK(r == 126 + 6 && strlen(b) == 127 && !strncmp(b + 126, "0", 1));
		(void)want;
	}

	/* Oracle: libc snprintf for flag/width/length combinations of integer conversions */
	{
		static const char *flags[] = { "", "#", "0", "-", "#0", "#-", "0-", "#0-", "-#" };
		static const char convs[] = "dixXou";
		static const char *lens[] = { "", "l", "ll", "z" };
		static const long long vals[] = { 0, 1, 7, 8, 255, 4096, 65535, -1, -42, 123456789, 0x7fffffffffffLL };
		int bad = 0;

		for (unsigned f = 0; f < sizeof flags / sizeof *flags; f++)
		for (int w = 0; w <= 12; w += (w < 3 ? 1 : 4))
		for (unsigned L = 0; L < 4; L++)
		for (const char *c = convs; *c; c++)
		for (unsigned vi = 0; vi < sizeof vals / sizeof *vals; vi++) {
			char fmt[32], mine[128], ref[128];

			snprintf(fmt, sizeof fmt, "[%%%s%d%s%c]", flags[f], w, lens[L], *c);
			switch (L) {
			case 0:
				if (*c == 'd' || *c == 'i') {
					int v = (int)vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				} else {
					unsigned v = (unsigned)vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				}
				break;
			case 1: case 3:
				if (*c == 'd' || *c == 'i') {
					long v = (long)vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				} else {
					unsigned long v = (unsigned long)vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				}
				break;
			default:
				if (*c == 'd' || *c == 'i') {
					long long v = vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				} else {
					unsigned long long v = (unsigned long long)vals[vi];
					ax_snprintk(mine, sizeof mine, fmt, v); snprintf(ref, sizeof ref, fmt, v);
				}
			}
			checks++;
			if (strcmp(mine, ref)) {
				if (bad++ < 5)
					printf("FAIL oracle fmt=%s val=%lld mine=%s ref=%s\n", fmt, vals[vi], mine, ref);
				fails++;
			}
		}
	}

	printf("klog fmt host tests (NOT run in QEMU): %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
