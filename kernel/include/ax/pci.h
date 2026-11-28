/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_PCI_H
#define AX_PCI_H

/* PCI/PCIe interface (T022). Contract owner: L01.
 * Freestanding-safe and host-safe: only ax/types.h and ax/pci_ids.h are included. */

#include <ax/types.h>
#include <ax/pci_ids.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AX_PCI_MAX_DEVS 64  /* static device table cap in the kernel */
#define AX_PCI_NUM_BARS 6

/* ---- Addressing ---- */
struct ax_pci_addr {
    u16 seg;
    u8 bus, dev, fn;
};

/* ---- Config access backend ----
 * Accesses are true width and the backend must NOT do read-modify-write: the Status
 * register has write-1-to-clear bits. width is 1, 2 or 4; off is 0..255 (legacy) or
 * 0..4095 (ECAM). A read of an absent device returns all-ones for the width
 * (0xFF, 0xFFFF, 0xFFFFFFFF). */
struct ax_pci_ops {
    u32 (*read)(void *ctx, struct ax_pci_addr a, u16 off, u8 width);
    void (*write)(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val);
    void *ctx;
};

void ax_pci_set_ops(const struct ax_pci_ops *ops);
u8 ax_pci_read8(struct ax_pci_addr a, u16 off);
u16 ax_pci_read16(struct ax_pci_addr a, u16 off);
u32 ax_pci_read32(struct ax_pci_addr a, u16 off);
void ax_pci_write8(struct ax_pci_addr a, u16 off, u8 v);
void ax_pci_write16(struct ax_pci_addr a, u16 off, u16 v);
void ax_pci_write32(struct ax_pci_addr a, u16 off, u32 v);

/* ---- BARs ---- */
enum {
    AX_PCI_BAR_NONE = 0,  /* unimplemented (size 0) */
    AX_PCI_BAR_IO,
    AX_PCI_BAR_MEM32,
    AX_PCI_BAR_MEM64
};

/* base == 0 on an implemented BAR means the firmware left it unassigned; drivers must not
 * treat 0 as a valid address. The upper half of a MEM64 BAR is type NONE, size 0. */
struct ax_pci_bar {
    u64 base;          /* 0 if unassigned */
    u64 size;          /* bytes; 0 = unimplemented */
    u8 type;           /* AX_PCI_BAR_* ; NONE when unimplemented */
    bool prefetchable;
};

/* ---- Device ---- */
struct ax_pci_dev {
    struct ax_pci_addr addr;
    u16 vendor, device;
    u32 class_code;  /* class<<16 | subclass<<8 | prog_if */
    u8 revision;
    u8 header_type;  /* header type with multifunction bit 7 masked off (raw 0x80 reads 0 here) */
    u8 secondary_bus;  /* bridges only */
    struct ax_pci_bar bar[AX_PCI_NUM_BARS];
    u8 irq_line, irq_pin;
    u16 subsys_vendor, subsys_device;
};

/* Enumeration. Fills out[0..max) from the kernel table (cap AX_PCI_MAX_DEVS) and returns
 * the number of devices found (copied, at most max). The find functions search the kernel
 * table and return NULL if there is no nth (0-based) match. find_class matches when
 * (dev.class_code & mask) == (class_code & mask). */
int ax_pci_enumerate(struct ax_pci_dev *out, int max);
const struct ax_pci_dev *ax_pci_find(u16 vendor, u16 device, int nth);
const struct ax_pci_dev *ax_pci_find_class(u32 class_code, u32 mask, int nth);

/* ---- Command register ---- */
/* Set / clear bits in the PCI Command register. bits is limited to AX_PCI_CMD_IO | AX_PCI_CMD_MEM |
 * AX_PCI_CMD_MASTER. Returns 0 on success, -1 on bad bits, absent device or read-back mismatch.
 * Implemented in pci_access.c (W02). Writes the 16-bit Command register only, never Status. */
int ax_pci_enable(const struct ax_pci_dev *d, u16 command_bits);
int ax_pci_disable(const struct ax_pci_dev *d, u16 command_bits);

/* ---- BAR probing and assignment ---- */
/* Address windows for assigning unassigned BARs. base is inclusive and is a bump cursor
 * (the allocator advances it); limit is exclusive. A window with base >= limit is empty. */
struct ax_pci_window {
    u64 io_base, io_limit;
    u64 mem_base, mem_limit;
    u64 pmem_base, pmem_limit;
};

/* Size BARs by writing all-ones and restoring, with decode disabled. 0 on success, <0 on error. */
int ax_pci_probe_bars(struct ax_pci_dev *d);
/* Assign unassigned BARs: align base up to the BAR size, assign, advance base. If it does not fit,
 * return -1, leave that BAR unassigned and the window unchanged. Prefetchable BARs prefer pmem,
 * falling back to mem; 64-bit MEM BARs may use mem or pmem. */
int ax_pci_assign_bars(struct ax_pci_dev *d, struct ax_pci_window *w);
/* Probe the expansion ROM BAR separately from bar[] (type 0 header at 0x30, type 1 at 0x38).
 * *size == 0 means no ROM. Decode is disabled during the probe and the enable bit is
 * preserved. Returns 0 or -1. */
int ax_pci_probe_rom(const struct ax_pci_dev *d, u64 *base, u64 *size);
/* Map BAR n through ax_mmio_map(base, size). NULL if unimplemented, I/O, unassigned or mapping fails. */
void *ax_pci_map_bar(const struct ax_pci_dev *d, int bar);

/* ---- Capabilities ---- */
struct ax_pci_msix {
    u16 cap_off;
    u16 table_size;
    u8 table_bar;
    u32 table_off;
    u8 pba_bar;
    u32 pba_off;
};

struct ax_pci_msi {
    u16 cap_off;
    u8 max_vectors;
    u8 enabled_vectors;
    bool is64;
    bool maskable;
};

struct ax_pci_virtio_cap {
    u16 cap_off;
    u8 cfg_type;
    u8 bar;
    u32 offset;
    u32 length;
    u32 notify_mult;  /* notify cap only, else 0 */
};

/* Offset of the first capability with this ID, or 0 if none (also 0 if the device has no
 * list, or the chain is malformed). Chains end on a revisited offset, pointer < 0x40, or 48 steps. */
u16 ax_pci_find_cap(const struct ax_pci_dev *d, u8 cap_id);
/* PCIe extended capabilities (from 0x100); 0 if none. Only tried when the device has the PCIe cap. */
u16 ax_pci_find_ext_cap(const struct ax_pci_dev *d, u16 id);
/* 0 ok, negative if absent or malformed. *out is left untouched on failure; a NULL d or out returns -1. */
int ax_pci_msi_info(const struct ax_pci_dev *d, struct ax_pci_msi *out);
int ax_pci_msix_info(const struct ax_pci_dev *d, struct ax_pci_msix *out);
/* Vendor-specific (id 0x09) caps. prev=0 starts. Returns 1 found (*off set), 0 end. */
int ax_pci_next_vendor_cap(const struct ax_pci_dev *d, u16 prev, u16 *off);
/* Returns 0 and fills *out, or -1 if this cap is malformed (bad offset/id/len, bar > 5, or a notify
 * cap shorter than 20 bytes). -1 does NOT mean end of list: the virtio spec says drivers ignore such
 * caps, so skip it, keep prev = that offset and call ax_pci_next_vendor_cap again. *out is left
 * untouched on -1; a NULL d or out returns -1. */
int ax_pci_virtio_cap(const struct ax_pci_dev *d, u16 cap_off, struct ax_pci_virtio_cap *out);

/* ---- Kernel entry points ---- */
/* Implemented in kernel/drivers/pci/pci_init.c. Chooses the backend (ECAM if MCFG parses and maps,
 * else legacy 0xCF8/0xCFC), enumerates, probes BARs, prints one printk line per device.
 * Returns 0 on success, negative on failure. Never fatal; kmain calls it unconditionally. */
int ax_pci_init(void);
/* Name of the active config backend: "ecam", "legacy" or "none" (before ax_pci_init or if
 * no backend could be set up). Implemented in pci_init.c (W04). Never NULL. */
const char *ax_pci_backend_name(void);
/* Implemented in kernel/drivers/pci/pci_selftest.c. Prints "AXV-TEST BEGIN pci", one
 * "AXV-TEST PASS|FAIL|SKIP pci.<case>" per case and "AXV-TEST END pci pass=N fail=M skip=K".
 * Returns the number of failed cases. Called only when AX_BOOT_TEST is defined. */
int ax_pci_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
