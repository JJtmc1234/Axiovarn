/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Minimal PCI ECAM helper for the AArch64 bring-up (T013 phase 2B spike).
 * Config space is reached through two callbacks taking an ECAM *offset*
 * (bus<<20 | dev<<15 | fn<<12 | reg), so the same code runs on a real ECAM
 * window in the guest and on an exactly-sized buffer in the host test.
 * Scope: bus 0, function 0 only; BAR0 only; memory BARs only (32 or 64 bit);
 * no bridges, no I/O BARs, no MSI. Not a PCI driver.
 */
#ifndef AX_A64_PCI_ECAM_H
#define AX_A64_PCI_ECAM_H
#include <stdint.h>

struct pci_cfg_ops {
	uint32_t (*rd)(void *ctx, uint32_t off);   /* 32-bit aligned read */
	void (*wr)(void *ctx, uint32_t off, uint32_t v);
	void *ctx;
};

#define PCI_ERR_ARG    (-1)
#define PCI_ERR_NODEV  (-2)
#define PCI_ERR_BAR    (-3)   /* I/O BAR, size 0, or window does not fit */

/* ECAM offset, or UINT32_MAX if an argument is out of range or reg is not 4-aligned. */
uint32_t pci_ecam_off(unsigned bus, unsigned dev, unsigned fn, unsigned reg);

/* Scan bus 0, function 0, devices 0..31 for vendor/device. Returns the ECAM
 * offset of the function (>= 0) or PCI_ERR_NODEV. */
int64_t pci_find(const struct pci_cfg_ops *o, uint16_t vendor, uint16_t device);

/* Size BAR0 of the function at `cfg`, place it naturally aligned inside
 * [win_base, win_base+win_size), enable memory decoding.  Returns 0 and fills
 * the two out-parameters, or a PCI_ERR_ code (BAR left restored on failure). */
int pci_bar0_assign(const struct pci_cfg_ops *o, uint32_t cfg, uint64_t win_base,
		    uint64_t win_size, uint64_t *addr, uint64_t *size);
#endif
