/* Runs the in-kernel suite kernel/mm/test_mm_copy.c ON THE HOST against the real
 * map.c, walk.c, pte.c and copy.c, with a fake PMM/HHDM (offset 0), fake TLB and fake
 * address spaces. Host only, NOT QEMU: it checks the suite logic and the mm code, not
 * real paging hardware. Build: see agents/L04-W08/STATE.md. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ax/paging.h>
#include <ax/mm_cpu.h>

unsigned axv_test_mm_copy(void);

static long outstanding;
uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
	void *p = aligned_alloc(4096, (size_t)4096 << order);
	if (!p) return 0;
	if (flags & AX_ALLOC_ZERO) memset(p, 0, (size_t)4096 << order);
	outstanding += 1L << order;
	return (uint64_t)(uintptr_t)p;
}
void ax_page_free(uint64_t phys, unsigned order) { outstanding -= 1L << order; free((void *)(uintptr_t)phys); }
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)phys; }

bool ax_mm_cpu_nx_enabled = true;
static const struct ax_mm_cpu_caps caps = { .nx = true, .pat = true, .pge = true, .phys_bits = 40, .virt_bits = 48 };
const struct ax_mm_cpu_caps *ax_mm_cpu_caps(void) { return &caps; }
uint64_t ax_pte_cache_bits(enum ax_cache_type t, bool large)
{
	(void)large;
	switch (t) { case AX_CACHE_WC: return AX_PTE_PWT; case AX_CACHE_UCMINUS: return AX_PTE_PCD;
	case AX_CACHE_UC: return AX_PTE_PCD | AX_PTE_PWT; default: return 0; }
}
void ax_tlb_flush_page(uint64_t virt) { (void)virt; }

struct fake_as { uint64_t root; };
static struct fake_as kas;
struct ax_aspace *ax_aspace_kernel(void) { return (struct ax_aspace *)&kas; }
struct ax_aspace *ax_aspace_current(void) { return (struct ax_aspace *)&kas; }
uint64_t ax_aspace_root_phys(const struct ax_aspace *as) { return ((const struct fake_as *)as)->root; }
struct ax_aspace *ax_aspace_new(void)
{
	struct fake_as *a = calloc(1, sizeof *a);
	a->root = ax_page_alloc(0, AX_ALLOC_ZERO);
	return (struct ax_aspace *)a;
}
void ax_aspace_destroy(struct ax_aspace *as) { free(as); }   /* tables leak by design here */
void ax_aspace_switch(struct ax_aspace *as) { (void)as; }

int main(void)
{
	kas.root = ax_page_alloc(0, AX_ALLOC_ZERO);
	unsigned f = axv_test_mm_copy();
	printf("w08_mm_copy_suite_host: %s (%u failures)\n", f ? "FAIL" : "PASS", f);
	return f != 0;
}
