/* SPDX-License-Identifier: MIT */
/* MOCK: host test of ax/io.h accessors against a plain RAM buffer. This is NOT real MMIO:
 * it proves width, offset, value and neighbour-byte integrity only, not UC ordering. */
#include <stdio.h>
#include <string.h>
#include <ax/io.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
	static unsigned char buf[64] __attribute__((aligned(16)));
	printf("MOCK io_test: accessors vs plain buffer (not real MMIO)\n");

	memset(buf, 0xAA, sizeof buf);
	writeb(0x11, buf + 1);
	CHECK(buf[0] == 0xAA && buf[1] == 0x11 && buf[2] == 0xAA);
	CHECK(readb(buf + 1) == 0x11);

	writew(0x2233, buf + 4);
	CHECK(buf[4] == 0x33 && buf[5] == 0x22 && buf[3] == 0xAA && buf[6] == 0xAA);
	CHECK(readw(buf + 4) == 0x2233);

	writel(0x44556677u, buf + 8);
	CHECK(buf[8] == 0x77 && buf[11] == 0x44 && buf[7] == 0xAA && buf[12] == 0xAA);
	CHECK(readl(buf + 8) == 0x44556677u);

	writeq(0x8899AABBCCDDEEFFull, buf + 16);
	CHECK(buf[16] == 0xFF && buf[23] == 0x88 && buf[15] == 0xAA && buf[24] == 0xAA);
	CHECK(readq(buf + 16) == 0x8899AABBCCDDEEFFull);

	/* narrow reads of a wide value: little-endian, exact width */
	CHECK(readb(buf + 16) == 0xFF && readw(buf + 16) == 0xEEFF && readl(buf + 16) == 0xCCDDEEFFu);
	CHECK(readl(buf + 20) == 0x8899AABBu);

	/* volatile-qualified and const pointers compile */
	volatile unsigned char *vp = buf + 32;
	const volatile void *cp = buf + 32;
	writel(0xDEADBEEFu, vp);
	CHECK(readl(cp) == 0xDEADBEEFu);

	ax_io_wmb();
	ax_io_rmb();

	printf("MOCK io_test: %s\n", fails ? "FAILED" : "all checks passed");
	return fails != 0;
}
