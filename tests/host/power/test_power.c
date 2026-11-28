/* SPDX-License-Identifier: MIT */
/* MOCK host test of kernel/power/power.c: a recorded sequence of port accesses against a tiny
 * fake PM1/reset model. Not hardware, not QEMU. Owner: L01-W02. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <setjmp.h>
#include <sys/prctl.h>
#include <ax/types.h>
#include <ax/power.h>

/* No core dump, ever (a dump raises a desktop popup): runs before main, also in every mutant build. */
__attribute__((constructor)) static void no_core_dump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

/* ---- recorder ---- */
static char evlog[262144];
static unsigned delays;
static char msglog[2048];

static void flush_delays(void)
{
	if (delays) {
		size_t n = strlen(evlog);
		snprintf(evlog + n, sizeof evlog - n, "D*%u ", delays);
		delays = 0;
	}
}
static void ev(const char *fmt, ...)
{
	va_list ap;
	size_t n;
	flush_delays();
	n = strlen(evlog);
	va_start(ap, fmt);
	vsnprintf(evlog + n, sizeof evlog - n, fmt, ap);
	va_end(ap);
	n = strlen(evlog);
	snprintf(evlog + n, sizeof evlog - n, " ");
}

/* ---- machine model ---- */
enum { OFF_NEVER, OFF_ON_SLP_EN, RST_ACPI, RST_CF9, RST_KBC };
static struct {
	u16 pm1a, pm1b;
	bool sci_on_smi;          /* writing acpi_enable to smi_cmd sets SCI_EN in pm1a */
	u16 smi_port; u8 smi_val;
	u16 reset_port;
	u8 cf9;
	bool kbc_busy_forever;
	int kind;                 /* what ends the run */
} M;
static jmp_buf out;
static int outcome;           /* 1 halt, 2 triple fault, 3 machine powered off/reset */
#define OC_HALT 1
#define OC_TRIPLE 2
#define OC_GONE 3

void pw_outb(u16 p, u8 v)
{
	ev("outb %04x=%02x", p, v);
	if (M.sci_on_smi && p == M.smi_port && v == M.smi_val) M.pm1a |= 1;
	if (p == 0xCF9) { M.cf9 = v; if (M.kind == RST_CF9 && (v & 0x04)) { outcome = OC_GONE; longjmp(out, 1); } }
	if (M.kind == RST_ACPI && p == M.reset_port) { outcome = OC_GONE; longjmp(out, 1); }
	if (M.kind == RST_KBC && p == 0x64 && v == 0xFE) { outcome = OC_GONE; longjmp(out, 1); }
}
void pw_outw(u16 p, u16 v)
{
	ev("outw %04x=%04x", p, v);
	if (p == 0x604) M.pm1a = v;
	if (p == 0x608) M.pm1b = v;
	if (M.kind == OFF_ON_SLP_EN && (v & 0x2000)) { outcome = OC_GONE; longjmp(out, 1); }
}
u8 pw_inb(u16 p)
{
	u8 v = 0;
	if (p == 0xCF9) v = M.cf9;
	if (p == 0x64) v = M.kbc_busy_forever ? 0x02 : 0x00;
	ev("inb %04x", p);
	return v;
}
u16 pw_inw(u16 p)
{
	u16 v = 0;
	if (p == 0x604) v = M.pm1a;
	if (p == 0x608) v = M.pm1b;
	ev("inw %04x", p);
	return v;
}
void pw_mmio_write8(u64 a, u8 v) { ev("mmio8 %llx=%02x", (unsigned long long)a, v); }
void pw_delay(void) { delays++; }
void pw_cli(void) { ev("cli"); }
void pw_halt(void) { ev("hlt"); outcome = OC_HALT; longjmp(out, 1); }
void pw_triple_fault(void) { ev("TRIPLE"); outcome = OC_TRIPLE; longjmp(out, 1); }
void printk(const char *fmt, ...)
{
	char b[256]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
	strncat(msglog, b, sizeof msglog - strlen(msglog) - 1);
	ev("PRINT");
}

/* ---- harness ---- */
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static void check_seq(int line, const char *got, const char *want)
{
	checks++;
	flush_delays();
	if (strcmp(got, want)) { fails++; printf("  FAIL line %d sequence\n    got : %s\n    want: %s\n", line, got, want); }
}
#define SEQ(want) check_seq(__LINE__, evlog, want)

static void reset_all(void)
{
	memset(&M, 0, sizeof M);
	evlog[0] = 0; msglog[0] = 0; delays = 0; outcome = 0;
	ax_power_set_hw(NULL);
}
static int run_off(void) { if (!setjmp(out)) ax_power_off(); return outcome; }
static int run_reboot(void) { if (!setjmp(out)) ax_power_reboot(); return outcome; }

static struct ax_power_hw base_hw(void)
{
	struct ax_power_hw h = { 0 };
	h.pm1a_cnt = 0x604; h.slp_typ_a = 5; h.s5_known = true;
	return h;
}

int main(void)
{
	struct ax_power_hw h;
	printf("MOCK TEST power.c shutdown/reboot (recorded port writes, not hardware, not QEMU)\n");

	/* 1. S5, ACPI already on, machine powers off at SLP_EN. PM1a keeps SCI_EN, SLP_TYP=5. */
	reset_all(); h = base_hw(); ax_power_set_hw(&h);
	M.pm1a = 0x0001; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	SEQ("inw 0604 cli inw 0604 outw 0604=1401 inw 0604 outw 0604=3401 ");
	CHECK(msglog[0] == 0);

	/* 2. S5 write, machine does NOT power off: one line, then hlt (never a silent spin) */
	reset_all(); h = base_hw(); ax_power_set_hw(&h);
	M.pm1a = 0x0001; M.kind = OFF_NEVER;
	CHECK(run_off() == OC_HALT);
	SEQ("inw 0604 cli inw 0604 outw 0604=1401 inw 0604 outw 0604=3401 D*100000 PRINT cli hlt ");
	CHECK(strstr(msglog, "still running; halting") != NULL);
	CHECK(strstr(msglog, "a=0x604") != NULL);

	/* 3. ACPI mode off: SMI_CMD enable byte first, then SCI_EN appears, then S5 */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	M.pm1a = 0x0000; M.sci_on_smi = true; M.smi_port = 0xB2; M.smi_val = 0xF0; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	SEQ("inw 0604 outb 00b2=f0 inw 0604 cli inw 0604 outw 0604=1401 inw 0604 outw 0604=3401 ");

	/* 4. SCI_EN never appears: bounded wait (1000 polls), message, S5 written anyway */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	M.pm1a = 0; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	CHECK(strstr(msglog, "SCI_EN not set") != NULL);
	{ const char *p = evlog; int polls = 0; while ((p = strstr(p, "inw 0604 D*1000")) != NULL) { polls++; p++; } CHECK(polls == 3000); }   /* bounded: 3000 polls */
	CHECK(strstr(evlog, "outb 00b2=f0") != NULL);
	CHECK(strstr(evlog, "outw 0604=3400") != NULL);   /* SLP_TYP 5 | SLP_EN, SCI_EN still 0 */

	/* 5. PM1b present: TYP a, TYP b, EN a, EN b; other PM1 bits are preserved (read-modify-write) */
	reset_all(); h = base_hw(); h.pm1b_cnt = 0x608; h.slp_typ_b = 3; ax_power_set_hw(&h);
	M.pm1a = 0x0001; M.pm1b = 0x0100; M.kind = OFF_NEVER;
	CHECK(run_off() == OC_HALT);
	CHECK(strstr(evlog, "outw 0604=1401 inw 0608 outw 0608=0d00 inw 0604 outw 0604=3401 inw 0608 outw 0608=2d00 ") != NULL);
	/* 0x0100 | typ3<<10 (0x0c00) = 0x0d00, then | 0x2000 = 0x2d00 */

	/* 6. unknown _S5_: fallback is logged */
	reset_all(); h = base_hw(); h.s5_known = false; h.slp_typ_a = 0; ax_power_set_hw(&h);
	M.pm1a = 1; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	CHECK(strstr(msglog, "_S5_ not found") != NULL);

	/* 6b. _S5_ found with SLP_TYP 0/0 (real QEMU q35/pc): that is a KNOWN value, no fallback line,
	 * and SLP_EN is written with TYP 0 (SCI_EN kept) */
	reset_all(); h = base_hw(); h.slp_typ_a = 0; h.s5_known = true; ax_power_set_hw(&h);
	M.pm1a = 1; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	CHECK(strstr(msglog, "_S5_ not found") == NULL);
	SEQ("inw 0604 cli inw 0604 outw 0604=0001 inw 0604 outw 0604=2001 ");

	/* 6c. real QEMU 11.1.2 q35 values (W09 evidence): smi 0xb2 enable 0x2, PM1a_CNT 0x604, _S5_ typ 0/0 known.
	 * Asserts the "fallback" line is NOT printed, so "typ == 0 means unknown" in the glue cannot hide here either. */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0x02; h.acpi_disable = 0x03;
	h.slp_typ_a = 0; h.slp_typ_b = 0; h.s5_known = true; h.reset_sup = true; h.reset_space = 1;
	h.reset_addr = 0xCF9; h.reset_value = 0x0F; ax_power_set_hw(&h);
	M.pm1a = 1; M.kind = OFF_NEVER;
	CHECK(run_off() == OC_HALT);
	CHECK(strstr(msglog, "fallback") == NULL && strstr(msglog, "_S5_ not found") == NULL);
	SEQ("inw 0604 cli inw 0604 outw 0604=0001 inw 0604 outw 0604=2001 D*100000 PRINT cli hlt ");
	/* q35 reboot: RESET_REG is I/O 0xcf9 with the FADT's own value 0x0f, NOT the CF9 constant 0x0e/0x02 */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.reset_sup = true; h.reset_space = 1; h.reset_addr = 0xCF9; h.reset_value = 0x0F;
	ax_power_set_hw(&h); M.kind = RST_ACPI; M.reset_port = 0xCF9;
	CHECK(run_reboot() == OC_GONE);
	SEQ("cli outb 0cf9=0f ");
	/* i440fx 'pc' machine: no reset register, PM1a 0xb004, SMI enable 0xf1: goes straight to CF9 */
	reset_all(); h = base_hw(); h.pm1a_cnt = 0xB004; h.smi_cmd = 0xB2; h.acpi_enable = 0xF1; h.slp_typ_a = 0; h.s5_known = true;
	ax_power_set_hw(&h);
	M.kind = RST_CF9;
	CHECK(run_reboot() == OC_GONE);
	SEQ("cli inb 0cf9 outb 0cf9=02 D*50 outb 0cf9=0e ");

	/* 7. no hardware info / hw-reduced / no PM1a: no port write at all, one line, hlt */
	reset_all();
	CHECK(run_off() == OC_HALT);
	SEQ("PRINT cli hlt ");
	reset_all(); h = base_hw(); h.hw_reduced = true; ax_power_set_hw(&h);
	CHECK(run_off() == OC_HALT);
	SEQ("PRINT cli hlt ");
	reset_all(); h = base_hw(); h.pm1a_cnt = 0; ax_power_set_hw(&h);
	CHECK(run_off() == OC_HALT);
	SEQ("PRINT cli hlt ");

	/* 8. reboot, nothing resets the machine: ACPI I/O reg, CF9, 8042, then triple fault (exact order) */
	reset_all(); h = base_hw(); h.reset_sup = true; h.reset_space = 1; h.reset_addr = 0xCF9; h.reset_value = 0x06;
	ax_power_set_hw(&h); M.kind = OFF_NEVER;
	CHECK(run_reboot() == OC_TRIPLE);
	SEQ("cli outb 0cf9=06 D*100000 inb 0cf9 outb 0cf9=02 D*50 outb 0cf9=0e D*100000 "
	    "inb 0064 outb 0064=fe D*100000 PRINT TRIPLE ");

	/* 9. reboot via ACPI RESET_REG stops the sequence there */
	reset_all(); h = base_hw(); h.reset_sup = true; h.reset_space = 1; h.reset_addr = 0x64; h.reset_value = 0xFE;
	ax_power_set_hw(&h); M.kind = RST_ACPI; M.reset_port = 0x64;
	CHECK(run_reboot() == OC_GONE);
	SEQ("cli outb 0064=fe ");

	/* 10. RESET_REG not supported: go straight to CF9; machine resets on the second CF9 write */
	reset_all(); h = base_hw(); h.reset_sup = false; h.reset_space = 1; h.reset_addr = 0x64; ax_power_set_hw(&h);
	M.kind = RST_CF9;
	CHECK(run_reboot() == OC_GONE);
	SEQ("cli inb 0cf9 outb 0cf9=02 D*50 outb 0cf9=0e ");

	/* 11. no hw info at all: CF9 / 8042 still work; CF9 keeps unrelated bits: (0x08 & ~4)|2 = 0x0a, then (0x08)|0x0e = 0x0e */
	reset_all(); M.cf9 = 0x08; M.kind = RST_KBC;
	CHECK(run_reboot() == OC_GONE);
	SEQ("cli inb 0cf9 outb 0cf9=0a D*50 outb 0cf9=0e D*100000 inb 0064 outb 0064=fe ");

	/* 12. memory-space RESET_REG and PCI-config space RESET_REG */
	reset_all(); h = base_hw(); h.reset_sup = true; h.reset_space = 0; h.reset_addr = 0xFED0C000ull; h.reset_value = 1;
	ax_power_set_hw(&h); M.kind = RST_KBC;
	CHECK(run_reboot() == OC_GONE);
	CHECK(strstr(evlog, "cli mmio8 fed0c000=01 D*100000 inb 0cf9 ") != NULL);
	reset_all(); h = base_hw(); h.reset_sup = true; h.reset_space = 2; h.reset_addr = 0x1234; ax_power_set_hw(&h);
	M.kind = RST_KBC;
	CHECK(run_reboot() == OC_GONE);
	CHECK(strstr(msglog, "space 2 not supported") != NULL);
	CHECK(strstr(evlog, "outb 0cf9=") != NULL);
	/* I/O reset address above 0xFFFF is refused, not truncated */
	reset_all(); h = base_hw(); h.reset_sup = true; h.reset_space = 1; h.reset_addr = 0x10064; h.reset_value = 0xFE;
	ax_power_set_hw(&h); M.kind = OFF_NEVER;
	CHECK(run_reboot() == OC_TRIPLE);
	CHECK(strstr(evlog, "outb 0064=fe D*100000 inb 0cf9") == NULL);

	/* 13. 8042 input buffer stuck busy: wait is bounded (10000 polls) and the pulse is still sent */
	reset_all(); M.kbc_busy_forever = true; M.kind = RST_KBC;
	CHECK(run_reboot() == OC_GONE);
	CHECK(strstr(evlog, "inb 0064 D*1 inb 0064") != NULL);

	/* 13b. ports above 0xFFFF are refused, never truncated (W12 F1) */
	reset_all(); h = base_hw(); h.pm1a_cnt = 0x10604; ax_power_set_hw(&h);
	CHECK(run_off() == OC_HALT);
	CHECK(strstr(evlog, "outw") == NULL && strstr(evlog, "inw") == NULL);
	CHECK(strstr(msglog, "above 0xFFFF") != NULL);
	reset_all(); h = base_hw(); h.pm1b_cnt = 0x10608; h.smi_cmd = 0x100B2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	M.pm1a = 1; M.kind = OFF_ON_SLP_EN;
	CHECK(run_off() == OC_GONE);
	CHECK(strstr(evlog, "0608") == NULL && strstr(evlog, "00b2") == NULL);

	/* 14. ax_power_acpi_enable() on its own (used by the power button): idempotent, no S5 write */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	M.pm1a = 1;
	CHECK(ax_power_acpi_enable() == 0);
	SEQ("inw 0604 ");                                  /* already on: one read, no SMI write */
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	M.sci_on_smi = true; M.smi_port = 0xB2; M.smi_val = 0xF0;
	CHECK(ax_power_acpi_enable() == 0);
	SEQ("inw 0604 outb 00b2=f0 inw 0604 ");
	CHECK(ax_power_acpi_enable() == 0);
	CHECK(strstr(evlog, "outb 00b2=f0 inw 0604 inw 0604") != NULL && strstr(evlog, "outb 00b2=f0 inw 0604 inw 0604 outb") == NULL);
	reset_all(); h = base_hw(); h.smi_cmd = 0xB2; h.acpi_enable = 0xF0; ax_power_set_hw(&h);
	CHECK(ax_power_acpi_enable() == -1);               /* never appears: bounded, fails */
	reset_all(); h = base_hw(); h.smi_cmd = 0; ax_power_set_hw(&h);
	CHECK(ax_power_acpi_enable() == -1);
	SEQ("inw 0604 ");                                  /* no SMI port: cannot enable, no write */
	reset_all();
	CHECK(ax_power_acpi_enable() == -1);               /* no hw info */
	SEQ("");

	printf("MOCK TEST result: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
