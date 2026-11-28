/* MADT glue: see madt_glue.h. Owner: L04-W06. */
#include <ax/ioapic.h>
#include <ax/log.h>
#include <ax/mmio.h>   /* W06: ax_phys_map_ro */
#include "acpi_madt.h"
#include "lapic.h"
#include "madt_glue.h"

static struct acpi_madt_info madt;
static int madt_ok;
static uint64_t hhdm;

/* ACPI tables may live outside the HHDM (base revision 3 left the XSDP page unmapped, QEMU/KVM
 * #PF seen by L06-W06). ax_phys_map_ro uses the HHDM when it covers the range and maps it
 * otherwise; NULL means failure, which the parser reports as ACPI_E_MAP (non-fatal here).
 * Weak reference: if T005 is not linked, fall back to the HHDM alias and rely on the caller's
 * memmap check (arch_init). Mappings are not released; the parser has no unmap hook. */
extern __typeof__(ax_phys_map_ro) ax_phys_map_ro __attribute__((weak));

static const void *hhdm_map(uint64_t phys, size_t len, void *ctx)
{
	(void)ctx;
	if (ax_phys_map_ro)
		return ax_phys_map_ro(phys, len);
	return (const void *)(uintptr_t)(hhdm + phys);
}

int ax_acpi_madt_init(uint64_t rsdp_phys, uint64_t hhdm_offset)
{
	if (!rsdp_phys) {
		ax_log(AX_LOG_ERR, "acpi: no RSDP from bootloader\n");
		return -1;
	}
	hhdm = hhdm_offset;
	const void *rsdp = hhdm_map(rsdp_phys, 36, 0);
	if (!rsdp) {
		ax_log(AX_LOG_ERR, "acpi: cannot map RSDP at 0x%lx\n", (unsigned long)rsdp_phys);
		return -1;
	}
	int rc = acpi_madt_load(rsdp, hhdm_map, 0, &madt);
	if (rc) {
		ax_log(AX_LOG_ERR, "acpi: MADT load failed (%d)\n", rc);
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
