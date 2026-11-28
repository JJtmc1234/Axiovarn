/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "fake_phys.h"
#include "fake_memmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static uint8_t *arena;
static uint64_t span;
static uint8_t *backed;          /* one byte per page: 1 = RAM */

#define MAX_SPAN (64ull << 30)

int fake_phys_init(uint64_t want)
{
	if (arena || want == 0 || want > MAX_SPAN)
		return -1;
	want = (want + FAKE_PAGE_SIZE - 1) & ~(FAKE_PAGE_SIZE - 1);
	/* One extra PROT_NONE page on each side: off-by-one walks off the arena fault. */
	size_t total = want + 2 * FAKE_PAGE_SIZE;
	void *p = mmap(NULL, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (p == MAP_FAILED)
		return -1;
	backed = calloc(want / FAKE_PAGE_SIZE, 1);
	if (!backed) {
		munmap(p, total);
		return -1;
	}
	arena = (uint8_t *)p + FAKE_PAGE_SIZE;
	span = want;
	return 0;
}

void fake_phys_fini(void)
{
	if (!arena)
		return;
	munmap(arena - FAKE_PAGE_SIZE, span + 2 * FAKE_PAGE_SIZE);
	free(backed);
	arena = NULL;
	backed = NULL;
	span = 0;
}

uint64_t fake_phys_span(void) { return span; }

static int range_ok(uint64_t base, uint64_t len)
{
	if (!arena || (base | len) & (FAKE_PAGE_SIZE - 1))
		return 0;
	return base <= span && len <= span - base;
}

int fake_phys_back(uint64_t base, uint64_t len)
{
	if (!range_ok(base, len))
		return -1;
	if (len == 0)
		return 0;
	if (mprotect(arena + base, len, PROT_READ | PROT_WRITE))
		return -1;
	memset(arena + base, 0, len);
	memset(backed + base / FAKE_PAGE_SIZE, 1, len / FAKE_PAGE_SIZE);
	return 0;
}

int fake_phys_unback(uint64_t base, uint64_t len)
{
	if (!range_ok(base, len))
		return -1;
	if (len == 0)
		return 0;
	/* Drop contents too: MADV_DONTNEED on private anonymous memory zero-fills on next touch. */
	if (madvise(arena + base, len, MADV_DONTNEED) || mprotect(arena + base, len, PROT_NONE))
		return -1;
	memset(backed + base / FAKE_PAGE_SIZE, 0, len / FAKE_PAGE_SIZE);
	return 0;
}

int fake_phys_is_backed(uint64_t phys)
{
	return arena && phys < span && backed[phys / FAKE_PAGE_SIZE];
}

int64_t fake_phys_back_memmap(const struct fake_memmap *m)
{
	if (!arena || !m)
		return -1;
	int64_t pages = 0;
	/* Walk page runs in the oracle's segments so we never scan 16 GiB page by page. */
	struct fake_seg seg;
	for (size_t i = 0; fake_memmap_usable_segment(m, i, &seg); i++) {
		if (seg.base >= span)
			continue;
		uint64_t end = seg.end > span ? span : seg.end;
		if (end <= seg.base)
			continue;
		if (fake_phys_back(seg.base, end - seg.base))
			return -1;
		pages += (end - seg.base) / FAKE_PAGE_SIZE;
	}
	return pages;
}

uint64_t fake_hhdm_offset(void) { return (uint64_t)(uintptr_t)arena; }

void *fake_p2v(uint64_t phys)
{
	return (arena && phys < span) ? arena + phys : NULL;
}

uint64_t fake_v2p(const void *virt)
{
	const uint8_t *v = virt;
	if (!arena || v < arena || v >= arena + span)
		return (uint64_t)-1;
	return (uint64_t)(v - arena);
}

void fake_phys_fill(uint64_t base, uint64_t len, uint8_t byte)
{
	if (arena && base <= span && len <= span - base)
		memset(arena + base, byte, len);
}

int fake_phys_all_equal(uint64_t base, uint64_t len, uint8_t byte)
{
	if (!arena || base > span || len > span - base)
		return 0;
	for (uint64_t i = 0; i < len; i++)
		if (arena[base + i] != byte)
			return 0;
	return 1;
}
