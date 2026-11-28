/* SPDX-License-Identifier: GPL-3.0-only */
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
     * PROTOCOL.md says base revision 3 returns it physical and revision 4 (the one
     * we request) returns it virtual (inside the HHDM); boot.c subtracts
     * hhdm_offset when the address is at or above it. */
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

/* Number of entries copied, 0 if the bootloader gave no memory map. */
size_t ax_boot_memmap_count(void);
/* Number of Limine entries NOT copied because the table (256) was full.
 * Nonzero means the map is truncated: callers must treat that as an error. */
size_t ax_boot_memmap_dropped(void);
/* Entry i, or NULL if i >= count. Pointer stays valid for the kernel's life. */
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i);

/* Framebuffer 0 as Limine described it, or NULL when there is no usable one:
 * response NULL, framebuffer_count 0, the array NULL, entry 0 NULL, or
 * memory_model != LIMINE_FRAMEBUFFER_RGB (so a non-RGB mode is refused rather
 * than drawn with wrong colours). Include <ax/limine.h> to read its fields. */
struct limine_framebuffer;
const struct limine_framebuffer *ax_boot_framebuffer(void);

/* Boot module (e.g. the initramfs) loaded by Limine from a `module_path:` line
 * in limine.conf. Finds the module whose path matches `path` exactly, or whose
 * path ends with `path` (so "/boot/initramfs.cpio.gz" and "initramfs.cpio.gz" both
 * work), or whose module_string equals `path`. Returns its address in the
 * higher-half direct map and stores its size in *len. Modules sit in the memory
 * map type "Executable and modules", which the HHDM maps from base revision 3 on
 * (PROTOCOL.md lines 396-402), so the pointer is directly readable. Limine does
 * not copy or decompress it for us (we request no internal modules).
 * Returns NULL and sets *len = 0 if path or len is NULL, there is no module
 * response, nothing matches, or the entry looks invalid. Never trusts NULL
 * pointers in the response; scans at most 64 modules. */
const void *ax_boot_module(const char *path, size_t *len);

/* Valid from kmain() onward. Never NULL. */
const struct ax_boot_info *ax_boot_info(void);

#endif
