/* SPDX-License-Identifier: GPL-3.0-only */
/* Converter from W01's struct ax_fadt_info (kernel/acpi/acpi_fadt.h) to the power button config. */
#ifndef AX_POWER_BUTTON_FADT_H
#define AX_POWER_BUTTON_FADT_H

#include <ax/power_button.h>
#include "../acpi/acpi_fadt.h"

#define AX_FADT_PWR_BUTTON (1u << 4)   /* FADT.Flags bit 4: power button is a control method device */

/* Plain field copy. Range checks (ports above 0xFFFF, short event block) are ax_pwrbtn_core_init's job. */
static inline void ax_pwrbtn_cfg_from_fadt(const struct ax_fadt_info *f, struct ax_pwrbtn_cfg *c)
{
	c->pm1a_evt = f->pm1a_evt_blk;
	c->pm1b_evt = f->pm1b_evt_blk;
	c->pm1a_cnt = f->pm1a_cnt_blk;
	c->pm1_evt_len = f->pm1_evt_len;
	c->smi_cmd = f->smi_cmd;
	c->acpi_enable = f->acpi_enable;
	c->hw_reduced = f->hw_reduced;
	c->ctl_method = !!(f->flags & AX_FADT_PWR_BUTTON);
	c->sci_int = f->sci_int;
}

#endif
