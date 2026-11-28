/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_ecam.c - PCIe ECAM config-space backend for the ax_pci_ops contract (T022, L01-W03).
 *
 * Each access is ONE true-width load or store (8, 16 or 32 bit) to the ECAM window.
 * There is never a read-modify-write: the PCI Status register has write-1-to-clear
 * bits, so widening a 16-bit write to 32 bits would clear status bits by accident.
 * The window is mapped uncached by ax_mmio_map, one bus (1 MiB) at a time on first
 * use, so a machine with a 256-bus window only maps the buses that are touched.
 * Failure handling: init fails as a whole only if the MCFG is unusable. A failed
 * ax_mmio_map for one bus makes accesses to THAT bus read all-ones (writes dropped);
 * the failure is not cached, so the next access retries, and every other bus keeps
 * working. See also pci_ecam.h.
 * x86 UC mappings need no fence; the asm barrier only stops compiler reordering. */
#include <ax/types.h>
#include <ax/boot.h>
#include <ax/printk.h>
#include "pci_ecam.h"

#define ECAM_BUS_SIZE (1ull << 20)

/* bus_virt[region][bus]: base of that bus's 1 MiB of config space, or NULL if not
 * mapped yet. */
static volatile u8 *bus_virt[AX_MCFG_MAX_REGIONS][256];
/* A failed ax_mmio_map is retried on the next access but logged only once per bus, so a dead window
 * is visible instead of looking like an empty bus. NOT SMP safe: the lazy maps have no lock (v1 is
 * single CPU, like ax_mmio_map itself). Take a lock around cfg_ptr before enabling other CPUs. */
static u8 map_failed_logged[AX_MCFG_MAX_REGIONS][256];

static void barrier(void) { __asm__ volatile("" ::: "memory"); }

static void drop_mappings(void)
{
    for (int r = 0; r < AX_MCFG_MAX_REGIONS; r++)
        for (int b = 0; b < 256; b++)
            if (bus_virt[r][b]) {
                ax_mmio_unmap((void *)bus_virt[r][b], ECAM_BUS_SIZE);
                bus_virt[r][b] = 0;
            }
    for (int r = 0; r < AX_MCFG_MAX_REGIONS; r++)
        for (int b = 0; b < 256; b++)
            map_failed_logged[r][b] = 0;
}

/* Pointer to register `off` of the function, or NULL (not decoded, bad offset,
 * unaligned for `width`, or the mapping failed). */
static volatile u8 *cfg_ptr(struct ax_pci_addr a, u16 off, u8 width)
{
    if (width != 1 && width != 2 && width != 4)
        return 0;
    if (off > 4096 - width || (off & (width - 1)) != 0 || a.dev > 31 || a.fn > 7)
        return 0;
    int ri = ax_mcfg_find(a.seg, a.bus);
    if (ri < 0)
        return 0;
    volatile u8 *v = bus_virt[ri][a.bus];
    if (!v) {
        const struct ax_mcfg_region *r = ax_mcfg_region(ri);
        u64 phys = r->base + ecam_bus_offset(r, a.bus);
        v = ax_mmio_map(phys, ECAM_BUS_SIZE);
        if (!v) {
            if (!map_failed_logged[ri][a.bus]) {
                map_failed_logged[ri][a.bus] = 1;
                printk("ecam: ax_mmio_map failed for seg %u bus %u (phys %llx), reads return all-ones\n",
                       a.seg, a.bus, (unsigned long long)phys);
            }
            return 0;
        }
        bus_virt[ri][a.bus] = v;
    }
    return v + (ax_ecam_offset(0, a.dev, a.fn, off));
}

static u32 ecam_read(void *ctx, struct ax_pci_addr a, u16 off, u8 width)
{
    (void)ctx;
    volatile u8 *p = cfg_ptr(a, off, width);
    u32 v;
    if (!p)
        return width == 1 ? 0xffu : width == 2 ? 0xffffu : 0xffffffffu;
    barrier();
    if (width == 1)
        v = *(volatile u8 *)p;
    else if (width == 2)
        v = *(volatile u16 *)p;
    else
        v = *(volatile u32 *)p;
    barrier();
    return v;
}

static void ecam_write(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val)
{
    (void)ctx;
    volatile u8 *p = cfg_ptr(a, off, width);
    if (!p)
        return;
    barrier();
    if (width == 1)
        *(volatile u8 *)p = (u8)val;
    else if (width == 2)
        *(volatile u16 *)p = (u16)val;
    else
        *(volatile u32 *)p = val;
    barrier();
}

int ax_pci_ecam_init_rsdp(u64 rsdp_phys, struct ax_pci_ops *ops)
{
    drop_mappings();
    int n = ax_mcfg_init(rsdp_phys);
    if (n <= 0)
        return n;
    for (int i = 0; i < n; i++) {
        const struct ax_mcfg_region *r = ax_mcfg_region(i);
        printk("ecam: seg %u buses %u-%u base %llx\n", r->seg, r->start_bus, r->end_bus,
               (unsigned long long)r->base);
    }
    ops->read = ecam_read;
    ops->write = ecam_write;
    ops->ctx = 0;
    return n;
}

int ax_pci_ecam_init(struct ax_pci_ops *ops)
{
    return ax_pci_ecam_init_rsdp(ax_boot_info()->rsdp_phys, ops);
}

void ax_pci_ecam_shutdown(void)
{
    drop_mappings();
    (void)ax_mcfg_init(0);   /* clears the region table */
}
