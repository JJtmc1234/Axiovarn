/* SPDX-License-Identifier: MIT */
/* Self-test of the fake PMM itself, so W08/W09 can trust it. HOST-TESTED only. */
#include <stdio.h>
#include <string.h>
#include <ax/paging.h>
#include "fake_phys.h"

static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS dma-fake.%s\n", name); } \
	else { fails++; printf("AXV-TEST FAIL dma-fake.%s\n", name); } } while (0)

int main(void)
{
	fake_phys_no_core();
	fake_phys_reset(0, 256);
	CHECK("frame0-reserved", fake_phys_free_pages() == 255);
	uint64_t a = ax_page_alloc(4, AX_ALLOC_ZERO);
	CHECK("alloc-nonzero", a != 0);
	CHECK("natural-align", (a & ((16 * 4096) - 1)) == 0);
	CHECK("tracked", fake_phys_is_allocated(a, 4) && fake_phys_free_pages() == 255 - 16);
	unsigned char *v = ax_phys_to_virt(a); int z = 1;
	for (int i = 0; i < 16 * 4096; i++) z &= v[i] == 0;
	CHECK("zero-flag-zeroes", z);
	CHECK("hhdm-roundtrip", ax_hhdm_virt_to_phys(v) == a && fake_phys_phys_to_host(a) == (void *)v);
	uint64_t b = ax_page_alloc(0, 0); unsigned char *w = ax_phys_to_virt(b);
	CHECK("no-zero-flag-poisons", w[0] == 0xA5 && w[4095] == 0xA5);
	ax_page_free(a, 3);  CHECK("wrong-order-free-rejected", fake_phys_bad_frees() == 1);
	ax_page_free(a + 4096, 4); CHECK("misaligned-free-rejected", fake_phys_bad_frees() == 2);
	ax_page_free(a, 4);  CHECK("free-ok", fake_phys_bad_frees() == 2 && !fake_phys_is_allocated(a, 4));
	ax_page_free(a, 4);  CHECK("double-free-rejected", ax_pmm_bad_frees() == 3);
	ax_page_free(b, 0);
	CHECK("all-free-again", fake_phys_free_pages() == 255);
	fake_phys_fail_next(1);
	CHECK("fail-injection", ax_page_alloc(0, 0) == 0 && ax_page_alloc(0, 0) != 0);
	CHECK("order-too-big", ax_page_alloc(AX_PMM_ORDER_MAX + 1, 0) == 0);

	/* DMA32 and base above 4 GiB: arena straddles the 4 GiB line by 16 frames */
	fake_phys_reset((1ull << 32) - 16 * 4096, 64);
	uint64_t lo = ax_page_alloc(2, AX_ALLOC_DMA32 | AX_ALLOC_ZERO);
	CHECK("dma32-below-4g", lo != 0 && lo + 4 * 4096 <= (1ull << 32));
	CHECK("normal-prefers-top", ax_page_alloc(0, 0) > (1ull << 32));
	CHECK("dma32-exhaust", ax_page_alloc(3, AX_ALLOC_DMA32) != 0 && ax_page_alloc(3, AX_ALLOC_DMA32) == 0);
	fake_phys_reset(1ull << 33, 64);
	CHECK("dma32-impossible-above-4g", ax_page_alloc(0, AX_ALLOC_DMA32) == 0);

	/* translate */
	fake_phys_reset(0x100000, 32);
	uint64_t p = ax_page_alloc(0, 0), t = 0;
	CHECK("translate-arena", ax_translate(ax_aspace_kernel(), (uint64_t)(uintptr_t)ax_phys_to_virt(p), &t, NULL) == 0 && t == p);
	CHECK("translate-unmapped", ax_translate(ax_aspace_kernel(), 0xFFFFFFFF80000000ull, &t, NULL) != 0);
	fake_translate_map(0xFFFFFFFF80000000ull, 0x200000, 8192);
	CHECK("translate-extra-map", ax_translate(ax_aspace_kernel(), 0xFFFFFFFF80001010ull, &t, NULL) == 0 && t == 0x201010);
	CHECK("translate-map-end", ax_translate(ax_aspace_kernel(), 0xFFFFFFFF80002000ull, &t, NULL) != 0);

	/* poison on free */
	fake_phys_reset(0, 16);
	fake_phys_poison_on_free(1);
	uint64_t q = ax_page_alloc(0, AX_ALLOC_ZERO); unsigned char *qv = ax_phys_to_virt(q);
	qv[10] = 1; ax_page_free(q, 0);
	CHECK("poison-on-free", qv[10] == 0xA5);
	CHECK("realloc-zero-after-poison", ax_page_alloc(0, AX_ALLOC_ZERO) == q && qv[10] == 0);
	fake_phys_poison_on_free(0);
	/* exhaustion + order 10 */
	fake_phys_reset(0, 2048);
	uint64_t big = ax_page_alloc(10, 0);
	CHECK("order10", big != 0 && ((big & ((1024 * 4096) - 1)) == 0));
	printf("AXV-TEST SUMMARY dma-fake pass=%d fail=%d\n", passes, fails);
	return fails != 0;
}
