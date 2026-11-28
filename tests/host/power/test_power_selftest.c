/* SPDX-License-Identifier: MIT */
/* MOCK test of kernel/power/power_selftest.c: CMOS boot counter through the port helpers, the console lines the
 * QEMU runner expects, and which power action is called. Not hardware, not QEMU. Owner: L01-W02.
 * Build with -DAX_BOOT_TEST -DAX_POWER_SELFTEST_MODE=<mode> and -DEXPECT_REBOOT=0|1. argv[1] = initial counter. */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <setjmp.h>
#include <sys/prctl.h>
#include <ax/types.h>
#include <ax/power.h>

__attribute__((constructor)) static void no_core_dump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static u8 cmos[256]; static u8 cmos_idx; static char ports[512]; static char out[2048];
static int off_calls, reboot_calls; static jmp_buf jb;
static void plog(const char *fmt, ...)
{ va_list ap; size_t n = strlen(ports); va_start(ap, fmt); vsnprintf(ports + n, sizeof ports - n, fmt, ap); va_end(ap); }

void pw_outb(u16 p, u8 v)
{
	plog("outb %02x=%02x ", p, v);
	if (p == 0x70) cmos_idx = v; else if (p == 0x71) cmos[cmos_idx & 0x7F] = v;
}
u8 pw_inb(u16 p) { plog("inb %02x ", p); return p == 0x71 ? cmos[cmos_idx & 0x7F] : 0; }
void pw_outw(u16 p, u16 v) { (void)p; (void)v; plog("UNEXPECTED-outw "); }
u16 pw_inw(u16 p) { (void)p; plog("UNEXPECTED-inw "); return 0; }
void pw_mmio_write8(u64 a, u8 v) { (void)a; (void)v; }
void pw_delay(void) {}
void pw_cli(void) {}
void pw_halt(void) {}
void pw_triple_fault(void) {}
void printk(const char *fmt, ...)
{ char b[256]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap); strncat(out, b, sizeof out - strlen(out) - 1); }
void ax_power_off(void) { off_calls++; longjmp(jb, 1); }
void ax_power_reboot(void) { reboot_calls++; longjmp(jb, 1); }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void run(u8 init, const char *want_lines, int want_off, int want_reboot, u8 want_counter)
{
	memset(cmos, 0, sizeof cmos); ports[0] = out[0] = 0; off_calls = reboot_calls = 0;
	cmos[0x40] = init; cmos[0x41] = 0xEE; cmos[0x3F] = 0xEE;
	if (!setjmp(jb)) ax_power_selftest();
	checks++;
	if (strcmp(out, want_lines)) { fails++; printf("  FAIL init=%u lines\n    got : %s    want: %s", init, out, want_lines); }
	CHECK(off_calls == want_off && reboot_calls == want_reboot);
	CHECK(cmos[0x40] == want_counter);
	CHECK(cmos[0x41] == 0xEE && cmos[0x3F] == 0xEE);                     /* only index 0x40 is touched */
	{ char want_ports[128];   /* index select, data read, index select, data write: nothing else */
	  snprintf(want_ports, sizeof want_ports, "outb 70=40 inb 71 outb 70=40 outb 71=%02x ", want_counter);
	  CHECK(!strcmp(ports, want_ports)); }
	CHECK(strstr(ports, "UNEXPECTED") == NULL);
}

int main(void)
{
	printf("MOCK TEST power_selftest.c mode=%s (CMOS counter + runner contract lines, not hardware, not QEMU)\n",
	       EXPECT_REBOOT ? "reboot" : "shutdown");
#if !EXPECT_REBOOT
	run(0,   "power: boot counter 1\npower: shutdown requested\n", 1, 0, 1);
	run(4,   "power: boot counter 5\npower: shutdown requested\n", 1, 0, 5);
	run(255, "power: boot counter 1\npower: shutdown requested\n", 1, 0, 1);   /* wrap never yields 0 */
#else
	run(0,   "power: boot counter 1\npower: reboot requested\n", 0, 1, 1);
	run(1,   "power: boot counter 2\npower: second boot seen, shutting down\n", 1, 0, 2);
	run(9,   "power: boot counter 10\npower: second boot seen, shutting down\n", 1, 0, 10);
#endif
	printf("MOCK TEST result: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
