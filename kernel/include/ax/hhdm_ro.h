/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/hhdm_ro.h - read-only HHDM alias of the kernel's text and rodata frames (T034 fix F2, L04-W03). */
#ifndef AX_HHDM_RO_H
#define AX_HHDM_RO_H
#include <stdint.h>

/* The kernel image runs from its own mapping (text RX, rodata R/NX), but the same physical frames are also
 * reachable through the HHDM, which Limine maps writable. A kernel write bug through that alias would
 * silently rewrite code or rodata despite CR0.WP. This clears the writable bit of the HHDM leaf of every
 * frame backing [__text_start, __data_start) (text, rodata, ax_fixup), splitting 1 GiB / 2 MiB leaves into
 * smaller ones where needed (new table pages come from the PMM, so call after ax_pmm_init and
 * ax_paging_init). data, bss and limine_requests frames are NOT touched: they are writable through the
 * image mapping anyway, so a writable alias adds no capability, and statics reached by physical address
 * must keep working. Local TLB is flushed. BSP only, before any AP starts (no TLB shootdown).
 * Returns the number of 4 KiB pages made read-only (>= 0) or a negative errno. *split_pages gets the
 * number of table pages allocated for splitting. */
int64_t ax_hhdm_protect_image(uint64_t hhdm_offset, uint64_t *split_pages);

#endif
