/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_POWER_INIT_H
#define AX_POWER_INIT_H
#include "../acpi/acpi_fadt.h"
#include <ax/power.h>
void ax_power_hw_from_fadt(const struct ax_fadt_info *f, struct ax_power_hw *h);
#endif
