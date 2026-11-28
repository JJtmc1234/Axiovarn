/* SPDX-License-Identifier: MIT */
/* MOCK test of power_init.c: struct ax_fadt_info -> struct ax_power_hw field mapping, against the REAL
 * acpi_fadt.h. Not hardware. Owner: L01-W02. Values for q35/pc are from W09's QEMU 11.1.2 dump. */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/types.h>
#include "power_init.h"

__attribute__((constructor)) static void no_core_dump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static struct ax_power_hw last; static int set_calls, load_rc; static struct ax_fadt_info load_info;
void ax_power_set_hw(const struct ax_power_hw *h) { set_calls++; if (h) last = *h; }
void printk(const char *f, ...) { (void)f; }
int ax_fadt_load(struct ax_fadt_info *o) { *o = load_info; return load_rc; }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
	struct ax_fadt_info f; struct ax_power_hw h;
	printf("MOCK TEST power_init.c field mapping (real acpi_fadt.h, not hardware)\n");

	/* q35 as dumped on QEMU 11.1.2: _S5_ found, typ 0/0 */
	memset(&f, 0, sizeof f);
	f.smi_cmd = 0xb2; f.acpi_enable = 0x2; f.acpi_disable = 0x3; f.pm1a_cnt_blk = 0x604;
	f.s5_status = AX_AML_OK; f.slp_typa = 0; f.slp_typb = 0;
	f.reset_supported = true; f.reset_reg.space_id = 1; f.reset_reg.address = 0xcf9; f.reset_value = 0xf;
	ax_power_hw_from_fadt(&f, &h);
	CHECK(h.smi_cmd == 0xb2 && h.acpi_enable == 2 && h.acpi_disable == 3);
	CHECK(h.pm1a_cnt == 0x604 && h.pm1b_cnt == 0);
	CHECK(h.s5_known);                       /* typ 0 with s5_status OK is KNOWN */
	CHECK(h.slp_typ_a == 0 && h.slp_typ_b == 0);
	CHECK(h.reset_sup && h.reset_space == 1 && h.reset_addr == 0xcf9 && h.reset_value == 0xf);
	CHECK(!h.hw_reduced);

	/* all fields distinct, typ nonzero */
	memset(&f, 0, sizeof f);
	f.smi_cmd = 0xb2; f.acpi_enable = 0xf0; f.acpi_disable = 0xf1; f.pm1a_cnt_blk = 0x604; f.pm1b_cnt_blk = 0x608;
	f.s5_status = AX_AML_OK; f.slp_typa = 5; f.slp_typb = 3; f.hw_reduced = true;
	f.reset_supported = true; f.reset_reg.space_id = 0; f.reset_reg.address = 0xfed0c000ull; f.reset_value = 6;
	ax_power_hw_from_fadt(&f, &h);
	CHECK(h.pm1b_cnt == 0x608 && h.slp_typ_a == 5 && h.slp_typ_b == 3 && h.hw_reduced);
	CHECK(h.reset_space == 0 && h.reset_addr == 0xfed0c000ull && h.reset_value == 6);

	/* _S5_ missing: not known, typ forced to 0 even if the struct holds junk */
	f.s5_status = AX_AML_E_NOTFOUND; f.slp_typa = 7; f.slp_typb = 7;
	ax_power_hw_from_fadt(&f, &h);
	CHECK(!h.s5_known && h.slp_typ_a == 0 && h.slp_typ_b == 0);
	f.s5_status = AX_AML_E_MALFORMED;
	ax_power_hw_from_fadt(&f, &h);
	CHECK(!h.s5_known);

	/* pc (i440fx): no reset register */
	memset(&f, 0, sizeof f);
	f.pm1a_cnt_blk = 0xb004; f.smi_cmd = 0xb2; f.acpi_enable = 0xf1; f.s5_status = AX_AML_OK;
	ax_power_hw_from_fadt(&f, &h);
	CHECK(!h.reset_sup && h.pm1a_cnt == 0xb004 && h.s5_known);

	/* ax_power_init: success hands the converted struct to ax_power_set_hw; failure clears it */
	memset(&load_info, 0, sizeof load_info); load_info.pm1a_cnt_blk = 0x604; load_info.s5_status = AX_AML_OK;
	load_rc = 0; set_calls = 0;
	CHECK(ax_power_init() == 0 && set_calls == 1 && last.pm1a_cnt == 0x604);
	load_rc = AX_FADT_E_NOFADT; set_calls = 0;
	CHECK(ax_power_init() == AX_FADT_E_NOFADT && set_calls == 1);

	printf("MOCK TEST result: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
