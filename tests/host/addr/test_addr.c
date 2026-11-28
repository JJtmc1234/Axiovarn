/* SPDX-License-Identifier: MIT */
/* Host test for kernel/mm/addr.c (L11-W03) against the frozen API in agents/L11/T023-PLAN.md.
 * Host-tested only. Needs kernel/mm/addr.c to exist. */
#include <stdio.h>
#include "../nocore.h"
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ax/dma.h>
#include <ax/pmm.h>
#include <ax/paging.h>

#define HHDM 0xffff800000000000ull
/* Stubs for the PMM/paging symbols addr.c uses (real headers: ax/pmm.h, ax/paging.h from L04 combo). */
static uint64_t hhdm_off = HHDM;
uint64_t ax_pmm_hhdm_offset(void) { return hhdm_off; }
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)(hhdm_off + phys); }
uint64_t ax_hhdm_virt_to_phys(const void *virt) { return (uint64_t)(uintptr_t)virt - hhdm_off; }
static int as_dummy;
struct ax_aspace *ax_aspace_kernel(void) { return (struct ax_aspace *)&as_dummy; }

/* Fake kernel mapping: virt 0xffffffff80000000.. -> phys 0x200000.. for 16 pages. */
#define KV 0xffffffff80000000ull
#define KP 0x200000ull
static int translate_calls;
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	(void)as; (void)flags; translate_calls++;
	if (virt >= KV && virt < KV + 16 * 4096) { *phys = KP + (virt - KV); return 0; }
	return -1;
}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
	ax_test_nocore();
	/* HHDM addresses: pure arithmetic, no page walk. */
	translate_calls = 0;
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(HHDM + 0x1234)) == 0x1234);
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(HHDM + 0x100000000ull)) == 0x100000000ull);
	CHECK(translate_calls == 0);
	/* Kernel-image addresses go through ax_translate, offset preserved. */
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(KV + 0x10)) == KP + 0x10);
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(KV + 5 * 4096 + 0xabc)) == KP + 5 * 4096 + 0xabc);
	CHECK(translate_calls == 2);
	/* Unmapped: 0. */
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(KV + 16 * 4096)) == 0);
	CHECK(ax_virt_to_phys((void *)(uintptr_t)0x1000) == 0);
	/* NULL must not be reported as a valid physical address. */
	CHECK(ax_virt_to_phys(NULL) == 0);
	/* phys_to_virt_dma is an alias of ax_phys_to_virt; round trip. */
	CHECK(ax_phys_to_virt_dma(0x5000) == ax_phys_to_virt(0x5000));
	CHECK((uint64_t)(uintptr_t)ax_phys_to_virt_dma(0x5000) == HHDM + 0x5000);
	CHECK(ax_virt_to_phys(ax_phys_to_virt_dma(0xdeadb000ull)) == 0xdeadb000ull);
	/* Bus address is identity on x86-64 without IOMMU. */
	CHECK(ax_phys_to_bus(0) == 0);
	CHECK(ax_phys_to_bus(0x12345000ull) == 0x12345000ull);
	CHECK(ax_phys_to_bus(0x1ffffffffull) == 0x1ffffffffull);
	/* Before ax_pmm_init (hhdm offset 0) the HHDM fast path is off: no bogus subtraction. */
	hhdm_off = 0; translate_calls = 0;
	CHECK(ax_virt_to_phys((void *)(uintptr_t)(HHDM + 0x1234)) == 0);
	CHECK(translate_calls == 1);
	hhdm_off = HHDM;
	if (fails) { printf("addr: %d failure(s)\n", fails); return 1; }
	printf("addr: all passed (%d checks)\n", checks);
	return 0;
}
