/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/dma.h - DMA-safe memory and address translation (T023, frozen API).
 * Change only via lead L11.
 * v1 restrictions (same as the PMM): NOT callable from IRQ context, single CPU only (no SMP safety).
 * Limits: size > 0, align a power of two <= 4096 (0 means 1), else NULL.
 * Waste: the block is rounded up to 2^order pages and the whole block is zeroed and held
 * (a 70 KiB request takes a 128 KiB block). ax_dma_free must pass the original size. */
#ifndef AX_DMA_H
#define AX_DMA_H
#include <stddef.h>
#include <stdint.h>

#define AX_DMA_32BIT (1u << 0)   /* phys + size <= 4 GiB */

/* Zeroed, physically contiguous memory. size > 0; align is a power of two <= 4096
 * (0 means 1). Returns NULL on failure or bad arguments. *phys_out gets the physical address. */
void    *ax_dma_alloc(size_t size, size_t align, uint64_t *phys_out);
void    *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys_out);

/* size must match the allocation. NULL-safe. Bad or double frees are rejected and counted. */
void     ax_dma_free(void *virt, size_t size);

/* HHDM addresses translate directly, others via ax_translate on the kernel address space.
 * Returns 0 if unmapped; 0 is unambiguous because the PMM never hands out frame 0. */
uint64_t ax_virt_to_phys(const void *virt);

/* Alias of ax_phys_to_virt, for drivers. */
void    *ax_phys_to_virt_dma(uint64_t phys);

/* Identity on x86-64 without an IOMMU. Drivers must still call it so an IOMMU can be added later. */
uint64_t ax_phys_to_bus(uint64_t phys);
#endif
