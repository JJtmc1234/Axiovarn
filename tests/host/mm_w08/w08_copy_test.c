/* Host test for kernel/mm/copy.c (L04-W08). Mocks ax_translate/ax_phys_to_virt
 * with a fake 8-page space where virt page 3 is unmapped. Host only, no QEMU. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <ax/paging.h>   /* real header; ax_phys_to_virt is declared in ax/pmm.h */

#define BASE 0x400000ull
#define NPAGES 8
#define UNMAPPED 3
static uint8_t *frames[NPAGES];

int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	(void)as; (void)flags;
	uint64_t i = (virt - BASE) / 4096;
	if (virt < BASE || i >= NPAGES || i == UNMAPPED) return -2;
	*phys = (uint64_t)(uintptr_t)frames[i];   /* "physical" = host pointer */
	return 0;
}
/* "physical" addresses are host pointers, so the HHDM offset is 0 */
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)phys; }

int ax_aspace_copy_to(struct ax_aspace *, uint64_t, const void *, size_t);
int ax_aspace_copy_from(struct ax_aspace *, void *, uint64_t, size_t);
int ax_aspace_zero(struct ax_aspace *, uint64_t, size_t);

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
	struct ax_aspace *as = (struct ax_aspace *)1;
	for (int i = 0; i < NPAGES; i++) { frames[i] = aligned_alloc(4096, 4096); memset(frames[i], 0xAA, 4096); }
	uint8_t src[9000], out[9000];
	for (int i = 0; i < 9000; i++) src[i] = (uint8_t)(i * 7 + 1);

	/* spans pages 0..2, unaligned start */
	CHECK(ax_aspace_copy_to(as, BASE + 100, src, 8000) == 0);
	memset(out, 0, sizeof out);
	CHECK(ax_aspace_copy_from(as, out, BASE + 100, 8000) == 0);
	CHECK(memcmp(src, out, 8000) == 0);
	/* bytes outside the range untouched */
	CHECK(frames[0][99] == 0xAA);
	CHECK(frames[1][0] == src[4096 - 100]);
	/* zero across a page boundary */
	CHECK(ax_aspace_zero(as, BASE + 4090, 20) == 0);
	for (int i = 4090; i < 4096; i++) CHECK(frames[0][i] == 0);
	for (int i = 0; i < 14; i++) CHECK(frames[1][i] == 0);
	/* hits the unmapped page 3 -> -EFAULT (14), earlier pages written */
	CHECK(ax_aspace_copy_to(as, BASE + 2 * 4096, src, 3 * 4096) == -14);
	CHECK(ax_aspace_copy_from(as, out, BASE + 3 * 4096, 1) == -14);
	CHECK(ax_aspace_zero(as, BASE + 3 * 4096 - 1, 2) == -14);
	CHECK(frames[2][4095] == 0);
	/* len 0, NULL space, wraparound */
	CHECK(ax_aspace_copy_to(as, BASE, src, 0) == 0);
	CHECK(ax_aspace_copy_to(0, BASE, src, 1) == -22);
	CHECK(ax_aspace_zero(as, ~0ull, 2) == -22);
	/* unmapped below base */
	CHECK(ax_aspace_copy_from(as, out, 0x1000, 1) == -14);

	printf("w08_copy_test: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
	return fails != 0;
}
