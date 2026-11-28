/* SPDX-License-Identifier: MIT */
/* Link and behaviour smoke check of kernel/mm/addr.c (W03) against the fake. HOST-TESTED only. */
#include <stdio.h>
#include <ax/paging.h>
#include <ax/dma.h>
#include "fake_phys.h"

static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS dma-addr-smoke.%s\n", name); } \
	else { fails++; printf("AXV-TEST FAIL dma-addr-smoke.%s\n", name); } } while (0)

int main(void)
{
	fake_phys_no_core();
	CHECK("hhdm-zero-before-reset", ax_pmm_hhdm_offset() == 0);
	fake_phys_reset(0x100000, 32);
	CHECK("hhdm-offset-set", ax_pmm_hhdm_offset() == fake_phys_hhdm_offset());
	uint64_t p = ax_page_alloc(0, AX_ALLOC_ZERO);
	void *v = ax_phys_to_virt(p);
	CHECK("virt-to-phys-hhdm", ax_virt_to_phys(v) == p);
	CHECK("virt-to-phys-offset", ax_virt_to_phys((char *)v + 0x123) == p + 0x123);
	CHECK("phys-to-virt-dma", ax_phys_to_virt_dma(p) == v);
	CHECK("phys-to-bus-identity", ax_phys_to_bus(p) == p);
	fake_translate_map(0xFFFFFFFF80000000ull, 0x400000, 4096);
	CHECK("virt-to-phys-translate", ax_virt_to_phys((void *)0xFFFFFFFF80000010ull) == 0x400010);
	CHECK("virt-to-phys-unmapped-zero", ax_virt_to_phys((void *)0xFFFFFFFF90000000ull) == 0);
	printf("AXV-TEST SUMMARY dma-addr-smoke pass=%d fail=%d\n", passes, fails);
	return fails != 0;
}
