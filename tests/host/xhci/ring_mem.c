/* SPDX-License-Identifier: MIT */
/* MOCK: DMA / heap / printk / ax_udelay mocks for the ring-layer tests (phys == virtual address). Not hardware. */
#include "ring_mem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ax/dma.h>
struct rfmem rfmem;
static int quiet = 1;
unsigned rf_printk_lines;
unsigned rf_printk_lines_get(void) { return rf_printk_lines; }
void rfmem_reset(void) { memset(&rfmem, 0, sizeof rfmem); rfmem.fail_after = -1; }

/* ---- memory mocks: phys == virtual address ---------------------------------------------------- */
struct blk { void *user, *orig; size_t size; struct blk *next; };
static struct blk *blks;

void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys_out)
{
	if (rfmem.fail_after == 0) return NULL;
	if (rfmem.fail_after > 0) rfmem.fail_after--;
	(void)align;
	void *orig = NULL;
	if (posix_memalign(&orig, 0x10000, 0x20000)) return NULL;
	memset(orig, 0, 0x20000);
	void *user = rfmem.force_cross ? (char *)orig + 0xFFC0 : orig;    /* 64-aligned but crosses the 64 KiB line */
	struct blk *b = malloc(sizeof *b);
	b->user = user; b->orig = orig; b->size = size; b->next = blks; blks = b;
	rfmem.allocs++; rfmem.live++; rfmem.last_flags = flags;
	*phys_out = (uint64_t)(uintptr_t)user;
	return user;
}
void *ax_dma_alloc(size_t size, size_t align, uint64_t *phys_out) { return ax_dma_alloc_flags(size, align, 0, phys_out); }
void ax_dma_free(void *virt, size_t size)
{
	if (!virt) return;
	for (struct blk **p = &blks; *p; p = &(*p)->next)
		if ((*p)->user == virt) {
			if ((*p)->size != size) { fprintf(stderr, "MOCK: ax_dma_free size mismatch\n"); abort(); }
			struct blk *b = *p; *p = b->next; free(b->orig); free(b);
			rfmem.frees++; rfmem.live--;
			return;
		}
	fprintf(stderr, "MOCK: ax_dma_free of unknown pointer\n"); abort();
}
/* Bus address -> host pointer, or NULL when [bus, bus+len) is not inside a live DMA block. The fake uses this so a
 * driver that hands out a wrong address makes a check fail instead of crashing the test. */
void *rfmem_host(uint64_t bus, size_t len)
{
	if (bus < rfmem.bus_off) return NULL;
	uintptr_t h = (uintptr_t)(bus - rfmem.bus_off);
	for (struct blk *b = blks; b; b = b->next)
		if (h >= (uintptr_t)b->user && h + len <= (uintptr_t)b->user + b->size) return (void *)h;
	return NULL;
}
void *ax_kzalloc(size_t n) { return calloc(1, n); }
void ax_kfree(void *p) { free(p); }

void printk(const char *fmt, ...)
{
	rf_printk_lines++;
	if (!quiet) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); }
}


/* The kernel path of xhci_core.h (no hw hooks) must never run in a host test: fail loudly if it does. */
void ax_udelay(uint32_t us) { (void)us; fprintf(stderr, "MOCK: ax_udelay called, the test is not using the hw hooks\n"); abort(); }

/* Identity unless a test sets rfmem.bus_off. Weak so a test that wants its own mapping (W13's) can define it. */
__attribute__((weak)) uint64_t ax_phys_to_bus(uint64_t phys) { return phys + rfmem.bus_off; }
