/* SPDX-License-Identifier: GPL-3.0-only */
/* MADT glue: see madt_glue.h. Owner: L04-W06. */
#include <ax/ioapic.h>
#include <ax/log.h>
#include "../../acpi/acpi_tables.h"   /* the one finder (L01-W03, owner L04) */
#include "acpi_madt.h"
#include "lapic.h"
#include "madt_glue.h"

static struct acpi_madt_info madt;
static int madt_ok;

/* rsdp_phys and hhdm_offset are kept for the existing prototype; the finder takes both from
 * ax_boot_info() and picks the mapper (ax_phys_map_ro or the HHDM, memmap-checked) itself. */
int ax_acpi_madt_init(uint64_t rsdp_phys, uint64_t hhdm_offset)
{
	int err = 0;

	(void)rsdp_phys;
	(void)hhdm_offset;
	const void *t = ax_acpi_find_table_err("APIC", 0, &err);
	if (!t) {
		ax_log(AX_LOG_ERR, "acpi: no MADT (finder error %d)\n", err);
		return -1;
	}
	/* acpi_madt_parse copies everything into the static `madt`, so the mapping is not kept. */
	int rc = acpi_madt_parse(t, ax_acpi_table_len(t), &madt);
	ax_acpi_put_table(t);
	if (rc) {
		ax_log(AX_LOG_ERR, "acpi: MADT parse failed (%d)\n", rc);
		return -1;
	}
	if (madt.truncated)
		ax_log(AX_LOG_WARN, "acpi: MADT has more entries than the kernel tables hold\n");

	for (uint32_t i = 0; i < madt.nioapics; i++) {
		const struct acpi_ioapic *io = &madt.ioapics[i];
		int r = ax_ioapic_add(io->id, io->addr, io->gsi_base);
		if (r)
			ax_log(AX_LOG_ERR, "acpi: ioapic %u add failed (%d)\n", (unsigned)io->id, r);
	}
	for (uint32_t i = 0; i < madt.noverrides; i++) {
		const struct acpi_iso *o = &madt.overrides[i];
		if (o->bus != 0)
			continue;
		int r = ax_ioapic_add_override(o->source, o->gsi, o->flags);
		if (r)
			ax_log(AX_LOG_ERR, "acpi: override irq %u add failed (%d)\n", (unsigned)o->source, r);
	}
	madt_ok = 1;
	ax_log(AX_LOG_INFO, "acpi: MADT lapic=0x%lx cpus=%u ioapics=%u overrides=%u nmis=%u\n",
	       (unsigned long)madt.lapic_base, (unsigned)madt.ncpus, (unsigned)madt.nioapics,
	       (unsigned)madt.noverrides, (unsigned)madt.nnmis);
	return madt.nioapics ? 0 : -1;
}

uint64_t ax_acpi_lapic_base(void) { return madt_ok ? madt.lapic_base : 0; }

const struct acpi_madt_info *ax_acpi_madt(void) { return madt_ok ? &madt : 0; }

void ax_acpi_apply_nmi(void)
{
	if (!madt_ok)
		return;
	uint32_t id = lapic_id(), uid = 0xFFFFFFFFu;
	int found = 0;
	for (uint32_t i = 0; i < madt.ncpus; i++)
		if (madt.cpus[i].apic_id == id) {
			uid = madt.cpus[i].acpi_uid;
			found = 1;
			break;
		}
	for (uint32_t i = 0; i < madt.nnmis; i++) {
		const struct acpi_nmi *n = &madt.nmis[i];
		if (n->acpi_uid == 0xFFFFFFFFu || (found && n->acpi_uid == uid))
			lapic_set_nmi(n->lint, n->flags);
	}
}
