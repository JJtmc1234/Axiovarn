// SPDX-License-Identifier: GPL-3.0-only
/* pci_enum.h - private to kernel/drivers/pci. Owner: L01-W04. */
#ifndef AX_PCI_ENUM_H
#define AX_PCI_ENUM_H
#include <ax/pci.h>

/* Mutable view of the enumerated device table, for pci_init.c to store probed BARs
 * so ax_pci_find() users see them. *count is the number of valid entries. */
struct ax_pci_dev *ax_pci_table(int *count);

#endif
