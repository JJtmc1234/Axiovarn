/* Boot information gathered from the Limine protocol before kmain().
 * Owner: L06-W02. More fields will be added later; do not rely on size. */
#ifndef AX_BOOT_H
#define AX_BOOT_H

#include <stddef.h>
#include <stdint.h>

struct ax_boot_info {
    /* Offset of the higher-half direct map: virt = phys + hhdm_offset.
     * 0 if the bootloader gave no HHDM response. */
    uint64_t hhdm_offset;
    /* Physical address of the ACPI RSDP, 0 if absent. Always physical:
     * base revision 3 returns it physical, revisions 2 and 4+ (we request 4) return it
     * virtual (inside the HHDM), and boot.c subtracts hhdm_offset in that case. */
    uint64_t rsdp_phys;
};

/* Physical memory map, copied from Limine's. Entries are sorted by base,
 * lowest first (guaranteed by the Limine protocol). */
enum ax_memmap_type {
    AX_MEM_USABLE = 0,
    AX_MEM_RESERVED,
    AX_MEM_ACPI_RECLAIMABLE,
    AX_MEM_ACPI_NVS,
    AX_MEM_BAD,
    AX_MEM_BOOTLOADER_RECLAIMABLE,   /* free after we stop using boot data */
    AX_MEM_KERNEL_AND_MODULES,
    AX_MEM_FRAMEBUFFER,
    AX_MEM_RESERVED_MAPPED,
    AX_MEM_UNKNOWN,                  /* a Limine type this header does not know */
};

struct ax_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint32_t type;                   /* enum ax_memmap_type */
};

/* Number of entries, 0 if the bootloader gave no memory map. */
size_t ax_boot_memmap_count(void);
/* Entry i, or NULL if i >= count. Pointer stays valid for the kernel's life. */
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i);

/* Valid from kmain() onward. Never NULL. */
const struct ax_boot_info *ax_boot_info(void);

#endif
