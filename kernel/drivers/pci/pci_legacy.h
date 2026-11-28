/* SPDX-License-Identifier: GPL-3.0-only */
/* pci_legacy.h - legacy (config mechanism 1) backend. Owner: L01-W02. */
#ifndef AX_PCI_LEGACY_H
#define AX_PCI_LEGACY_H
#include <ax/pci.h>

/* Backend ops: ports 0xCF8 (address) and 0xCFC..0xCFF (data), segment 0 and
 * offsets 0..255 only. Out-of-range or misaligned accesses behave like an
 * absent device (reads all-ones, writes dropped). ctx is unused. */
extern const struct ax_pci_ops ax_pci_legacy_ops;

/* Convenience: ax_pci_set_ops(&ax_pci_legacy_ops). */
void ax_pci_legacy_register(void);

#endif
