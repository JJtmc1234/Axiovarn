/* SPDX-License-Identifier: GPL-3.0-only */
/* power_init.c - glue between W01's FADT/_S5_ loader and power.c (T031 slice A, L01-W02).
 * ax_power_hw_from_fadt() is pure and host-testable; ax_power_init() calls the loader.
 * TEMPORARY: acpi_fadt.h lives on agent/L01-W01-t031a until Archie merges it. Until then this file
 * compiles to nothing (the __has_include guard); delete the guard once acpi_fadt.h is on main. */
#if __has_include("../acpi/acpi_fadt.h")
#include <ax/types.h>
#include <ax/power.h>
#include <ax/printk.h>
#include "../acpi/acpi_fadt.h"
#include "power_init.h"

void ax_power_hw_from_fadt(const struct ax_fadt_info *f, struct ax_power_hw *h)
{
	*h = (struct ax_power_hw){ 0 };
	h->smi_cmd = f->smi_cmd;
	h->acpi_enable = f->acpi_enable;
	h->acpi_disable = f->acpi_disable;
	h->pm1a_cnt = f->pm1a_cnt_blk;
	h->pm1b_cnt = f->pm1b_cnt_blk;
	h->s5_known = (f->s5_status == AX_AML_OK);
	h->slp_typ_a = h->s5_known ? f->slp_typa : 0;   /* documented fallback: type 0 */
	h->slp_typ_b = h->s5_known ? f->slp_typb : 0;
	h->hw_reduced = f->hw_reduced;
	h->reset_sup = f->reset_supported;
	h->reset_space = f->reset_reg.space_id;
	h->reset_addr = f->reset_reg.address;
	h->reset_value = f->reset_value;
}

int ax_power_init(void)
{
	struct ax_fadt_info info;
	struct ax_power_hw hw;
	int rc = ax_fadt_load(&info);

	if (rc != AX_FADT_OK) {
		printk("ax_power: FADT load failed (%d); shutdown unavailable, reboot uses 0xCF9/8042\n", rc);
		ax_power_set_hw(NULL);
		return rc;
	}
	ax_power_hw_from_fadt(&info, &hw);
	ax_power_set_hw(&hw);
	printk("ax_power: pm1a=0x%x pm1b=0x%x s5=%s reset_reg=%s\n", (unsigned)hw.pm1a_cnt, (unsigned)hw.pm1b_cnt,
	       hw.s5_known ? "found" : "fallback", hw.reset_sup ? "yes" : "no");
	return 0;
}
#endif
