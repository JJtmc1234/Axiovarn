/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_ecam.h - private header shared by pci_mcfg.c and pci_ecam.c (L01-W03, T022).
 * Not part of the public PCI API (that is ax/pci.h, owned by W01). */
#ifndef AX_PCI_ECAM_H
#define AX_PCI_ECAM_H

#include <stddef.h>
#include <stdint.h>
#include <ax/types.h>
#include <ax/pci.h>

/* ax/mmio.h (T005, L04-W06 branch agent/L04-W06-mm 0314d5a) is not on main yet. Use it when
 * it exists, otherwise declare the same four signatures locally. TEMPORARY: delete the
 * #else branch once ax/mmio.h is on main. */
#if __has_include(<ax/mmio.h>)
#include <ax/mmio.h>
#else
void *ax_mmio_map(uint64_t phys, size_t len);
void ax_mmio_unmap(void *virt, size_t len);
const void *ax_phys_map_ro(uint64_t phys, size_t len);
void ax_phys_unmap_ro(const void *virt, size_t len);
#endif

#define AX_MCFG_MAX_REGIONS 8

/* Error codes for ax_mcfg_init / ax_pci_ecam_init (negative). */
#define AX_MCFG_E_NORSDP   (-1)  /* rsdp_phys is 0 */
#define AX_MCFG_E_MAP      (-2)  /* could not map a table */
#define AX_MCFG_E_RSDP     (-3)  /* bad signature, checksum or length */
#define AX_MCFG_E_NOROOT   (-4)  /* no usable XSDT/RSDT */
#define AX_MCFG_E_NOMCFG   (-5)  /* root table fine, but no valid MCFG region */

/* One ECAM window. `base` is the MCFG "base address" field. It is the address that
 * bus 0 of the segment WOULD have, not the address of start_bus: the address of
 * function (bus, dev, fn) register `off` is
 *     base + ((u64)bus << 20 | dev << 15 | fn << 12 | off)
 * and only buses start_bus..end_bus are decoded (mapped) by this window.
 * Source for the convention (Linux master, fetched 2026-11-28):
 *  - arch/x86/pci/mmconfig_64.c mcfg_ioremap(): maps cfg->address + (start_bus << 20) and then
 *    does `addr -= PCI_MMCFG_BUS_OFFSET(cfg->start_bus)`, and pci_dev_base() returns
 *    cfg->virt + (PCI_MMCFG_BUS_OFFSET(bus) | (devfn << 12)): bus 0 relative.
 *  - arch/x86/pci/mmconfig-shared.c: res->start = addr + PCI_MMCFG_BUS_OFFSET(start).
 *  - drivers/acpi/pci_mcfg.c pci_mcfg_lookup(): res.start = root->mcfg_addr + (bus_res->start << 20)
 *    where mcfg_addr is the MCFG entry address, again bus 0 relative.
 * Not checked against the PCI Firmware spec text itself (not available here). On q35 start_bus
 * is 0 so QEMU cannot distinguish the two readings; tests/host/pci_ecam covers start_bus=1. */
struct ax_mcfg_region {
    u64 base;
    u16 seg;
    u8  start_bus;
    u8  end_bus;
};

/* Pure helpers (no hardware access, host-testable). */
/* The one place the "base is bus 0" convention lives. Offset from region->base of the
 * first byte of bus `bus`; callers must have checked start_bus <= bus <= end_bus. */
static inline u64 ecam_bus_offset(const struct ax_mcfg_region *r, u8 bus)
{
    (void)r;                      /* base is bus 0 relative, so start_bus does not enter */
    return (u64)bus << 20;
}

static inline u64 ax_ecam_offset(u8 bus, u8 dev, u8 fn, u16 off)
{
    return ((u64)bus << 20) | ((u64)(dev & 0x1f) << 15) | ((u64)(fn & 7) << 12) |
           (u64)(off & 0xfff);
}

/* pci_mcfg.c: parse RSDP -> XSDT (rev >= 2) or RSDT (rev 0/1) -> every MCFG.
 * Returns the number of regions accepted (>0) or a negative AX_MCFG_E_*.
 * Replaces any previously parsed set. Malformed tables are skipped or rejected,
 * never trusted: every length is bounds-checked before the memory is read. */
int ax_mcfg_init(u64 rsdp_phys);
int ax_mcfg_count(void);
/* Region i (0 <= i < count) or NULL. Valid until the next ax_mcfg_init. */
const struct ax_mcfg_region *ax_mcfg_region(int i);
/* Index of the region decoding (seg, bus), or -1. */
int ax_mcfg_find(u16 seg, u8 bus);

/* pci_ecam.c: ECAM backend.
 * Map failure policy: a failed ax_mmio_map for one bus only affects that bus (reads
 * all-ones, writes dropped, retried on next access); other buses stay usable.
 * ax_pci_ecam_init() parses MCFG from ax_boot_info()->rsdp_phys and, on success,
 * fills *ops so the caller can pass it to ax_pci_set_ops(). Mappings are made
 * lazily, one bus (1 MiB) at a time, on first access. Returns >0 (region count)
 * or a negative AX_MCFG_E_*. */
int ax_pci_ecam_init(struct ax_pci_ops *ops);
/* Same, from an explicit RSDP (used by host tests and by early callers). */
int ax_pci_ecam_init_rsdp(u64 rsdp_phys, struct ax_pci_ops *ops);
/* Drop every bus mapping (ax_mmio_unmap) and forget the regions. */
void ax_pci_ecam_shutdown(void);

#endif
