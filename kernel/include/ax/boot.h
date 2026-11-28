/* Boot information gathered from the Limine protocol before kmain().
 * Owner: L06-W02. More fields will be added later; do not rely on size. */
#ifndef AX_BOOT_H
#define AX_BOOT_H

#include <stdint.h>

struct ax_boot_info {
    /* Offset of the higher-half direct map: virt = phys + hhdm_offset.
     * 0 if the bootloader gave no HHDM response. */
    uint64_t hhdm_offset;
    /* Physical address of the ACPI RSDP, 0 if absent. Always physical:
     * base revision 3 returns it physical, revisions 2 and 4+ return it
     * virtual (inside the HHDM), and boot.c subtracts hhdm_offset in that case. */
    uint64_t rsdp_phys;
};

/* Valid from kmain() onward. Never NULL. */
const struct ax_boot_info *ax_boot_info(void);

#endif
