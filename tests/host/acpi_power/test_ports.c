// SPDX-License-Identifier: MIT
/* MOCK self-test of the port recorder (apm_ports.h). */
#include <setjmp.h>
#include "apm_test.h"
#include "apm_ports.h"

static jmp_buf jb;
static int hook_calls;

static void hook(uint16_t port, uint8_t width, uint32_t val, void *ctx)
{
	hook_calls++;
	if (port == 0x604 && (val & 0x2000))      /* SLP_EN: the machine "powers off" */
		longjmp(*(jmp_buf *)ctx, 1);
	(void)width;
}

int main(void)
{
	APM_BEGIN("acpi_power port recorder");
	uint32_t v;
	uint8_t w;

	apm_ports_reset();
	CHECK_EQ(apm_inb(0x70), 0xFF);              /* default is all-ones, masked to width */
	CHECK_EQ(apm_inw(0x70), 0xFFFF);
	CHECK_EQ(apm_inl(0x70), 0xFFFFFFFFu);
	apm_outb(0xb2, 0xf1);
	apm_outw(0x604, 0x2400);
	apm_outl(0xcf8, 0x80000000u);
	CHECK_EQ(apm_ports.n, 6);
	CHECK_EQ(apm_writes_to(0xb2), 1);
	CHECK_EQ(apm_reads_from(0x70), 3);
	CHECK(apm_last_write(0x604, &v, &w) && v == 0x2400 && w == 2);
	CHECK(!apm_last_write(0x999, &v, &w));
	CHECK_EQ(apm_first_write_index(0xb2), 3);
	CHECK_EQ(apm_first_write_index(0x604), 4);
	CHECK_EQ(apm_first_write_index(0x1), -1);

	/* width masking on write */
	apm_ports_reset();
	apm_port_write(0x10, 1, 0x1234);
	CHECK(apm_last_write(0x10, &v, &w) && v == 0x34 && w == 1);

	/* scripted reads: a sequence, then the last value repeats; other widths/ports unaffected */
	apm_ports_reset();
	{
		static const uint32_t seq[] = { 0x0000, 0x0100, 0x8100 };
		CHECK_EQ(apm_ports_script_reads(0x600, 2, seq, 3), 0);
	}
	CHECK_EQ(apm_inw(0x600), 0x0000);
	CHECK_EQ(apm_inw(0x600), 0x0100);
	CHECK_EQ(apm_inw(0x600), 0x8100);
	CHECK_EQ(apm_inw(0x600), 0x8100);
	CHECK_EQ(apm_inl(0x600), 0xFFFFFFFFu);
	CHECK_EQ(apm_inw(0x602), 0xFFFF);
	apm_ports_set_default(0);
	CHECK_EQ(apm_inw(0x602), 0);
	CHECK(apm_ports_script_reads(0x1, 1, NULL, 0) < 0);
	for (int i = 0; i < 20; i++)
		(void)apm_ports_script_reads(0x700 + i, 1, (const uint32_t[]){ 1 }, 1);
	CHECK(apm_ports.nscript <= APM_SCRIPT_MAX);

	/* log overflow is counted, not hidden */
	apm_ports_reset();
	for (int i = 0; i < APM_LOG_MAX + 5; i++)
		apm_outb(0x20, (uint8_t)i);
	CHECK_EQ(apm_ports.n, APM_LOG_MAX);
	CHECK_EQ(apm_ports.dropped, 5);

	/* write hook can end a noreturn path via longjmp, after the write was logged */
	apm_ports_reset();
	hook_calls = 0;
	apm_ports_set_write_hook(hook, &jb);
	if (setjmp(jb) == 0) {
		apm_outb(0xb2, 0xf1);
		apm_outw(0x604, 0x2000);              /* never returns */
		CHECK(!"hook should have jumped");
	}
	CHECK_EQ(hook_calls, 2);
	CHECK(apm_last_write(0x604, &v, NULL) && v == 0x2000);

	return APM_END();
}
