/* SPDX-License-Identifier: GPL-3.0-only */
/* Address spaces (T005, L04-W02). x86-64 4-level paging.
 *
 * Kernel half = PML4 slots 256..511, shared by every space: ax_paging_init
 * pre-populates all of them in the kernel space and ax_aspace_new copies those
 * entries, so later kernel mappings show up everywhere.
 * User half = slots 0..255, private to each space.
 *
 * Ownership convention (agreed with W10/W01, defined in ax/pte.h): a leaf PTE
 * with software bit 9 (AX_PTE_OWNED) set owns its frame: ax_unmap/ax_aspace_destroy free it,
 * ax_aspace_clone copies it. Leaf PTEs without the bit (ax_map of device or
 * shared frames) are never freed and are shared by reference on clone.
 * Intermediate tables in the user half are always owned by the space.
 *
 * BSP only for now: the "current space" is one static, TODO per-CPU.
 */
#include <stddef.h>
#include <stdint.h>
#include <ax/alloc.h>
#include <ax/pmm.h>
#include <ax/cpu.h>
#include <ax/paging.h>
#include <ax/pte.h>

#define ENTRIES 512
#define KERNEL_FIRST_SLOT 256

struct ax_aspace {
	uint64_t root_phys;
	uint64_t *root;     /* HHDM virtual address of the PML4 */
};

static struct ax_aspace kernel_as;
static struct ax_aspace *current_as;

static uint64_t hhdm;  /* set by ax_paging_init; virt = phys + hhdm */

static void *phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)(phys + hhdm); }
static uint64_t *tbl(uint64_t phys) { return (uint64_t *)phys_to_virt(phys); }

static void copy_page(void *dst, const void *src, size_t bytes)
{
	uint64_t *d = dst;
	const uint64_t *s = src;
	for (size_t i = 0; i < bytes / 8; i++)
		d[i] = s[i];
}

static uint64_t alloc_table(void)
{
	return ax_page_alloc(0, AX_ALLOC_ZERO);
}

int ax_paging_init(uint64_t hhdm_offset)
{
	hhdm = hhdm_offset;
	kernel_as.root_phys = ax_pte_get_phys(ax_read_cr3(), 0);
	kernel_as.root = tbl(kernel_as.root_phys);
	/* Pre-populate every empty kernel slot with a zeroed PDPT so kernel
	 * mappings added later are visible in all spaces. */
	for (int i = KERNEL_FIRST_SLOT; i < ENTRIES; i++) {
		if (kernel_as.root[i] & AX_PTE_P)
			continue;
		uint64_t t = alloc_table();
		if (!t)
			return -12; /* -ENOMEM */
		kernel_as.root[i] = t | AX_PTE_P | AX_PTE_W;
	}
	current_as = &kernel_as;
	return 0;
}

struct ax_aspace *ax_aspace_kernel(void) { return &kernel_as; }
struct ax_aspace *ax_aspace_current(void) { return current_as; }
uint64_t ax_aspace_root_phys(const struct ax_aspace *as) { return as->root_phys; }

struct ax_aspace *ax_aspace_new(void)
{
	struct ax_aspace *as = ax_alloc(sizeof(*as)); /* zeroed */
	if (!as)
		return NULL;
	as->root_phys = alloc_table();
	if (!as->root_phys) {
		ax_free(as);
		return NULL;
	}
	as->root = tbl(as->root_phys);
	for (int i = KERNEL_FIRST_SLOT; i < ENTRIES; i++)
		as->root[i] = kernel_as.root[i];
	return as;
}

/* Free the contents of one user-half table and the table itself.
 * level: 1 = PT, 2 = PD, 3 = PDPT. Safe on partially built trees. */
static void free_table(uint64_t phys, int level)
{
	uint64_t *t = tbl(phys);
	for (int i = 0; i < ENTRIES; i++) {
		uint64_t e = t[i];
		if (!(e & AX_PTE_P))
			continue;
		int leaf = level == 1 || ax_pte_is_huge(e, level);
		if (!leaf)
			free_table(ax_pte_get_phys(e, 0), level - 1);
		else if (e & AX_PTE_OWNED) {
			if (level == 1)
				ax_page_free(ax_pte_get_phys(e, 1), 0);
			else if (level == 2)
				ax_page_free(ax_pte_get_phys(e, 2), 9);
			/* owned 1 GiB leaves are not supported (order > AX_ORDER_MAX) */
		}
	}
	ax_page_free(phys, 0);
}

void ax_aspace_destroy(struct ax_aspace *as)
{
	if (!as || as == &kernel_as)
		return;
	if (as == current_as)
		ax_panic("ax_aspace_destroy: space is current");
	for (int i = 0; i < KERNEL_FIRST_SLOT; i++)
		if (as->root[i] & AX_PTE_P)
			free_table(ax_pte_get_phys(as->root[i], 0), 3);
	ax_page_free(as->root_phys, 0);
	ax_free(as);
}

/* Deep copy of one user-half table. Returns 0 or -1 (ENOMEM). The destination
 * entry is stored before its children are filled so that a failure leaves a
 * tree free_table can tear down. */
static int clone_table(uint64_t dst_phys, uint64_t src_phys, int level)
{
	uint64_t *d = tbl(dst_phys);
	const uint64_t *s = tbl(src_phys);
	for (int i = 0; i < ENTRIES; i++) {
		uint64_t e = s[i];
		if (!(e & AX_PTE_P))
			continue;
		int leaf = level == 1 || ax_pte_is_huge(e, level);
		uint64_t child = ax_pte_get_phys(e, leaf ? level : 0);
		if (!leaf) {
			uint64_t nt = alloc_table();
			if (!nt)
				return -1;
			d[i] = (e & ~child) | nt;
			if (clone_table(nt, child, level - 1))
				return -1;
		} else if (!(e & AX_PTE_OWNED)) {
			d[i] = e;               /* shared by reference, still not owned */
		} else if (level == 1 || level == 2) {
			unsigned order = level == 1 ? 0 : 9;
			uint64_t nf = ax_page_alloc(order, 0);
			if (!nf)
				return -1;
			copy_page(phys_to_virt(nf), phys_to_virt(child),
				  AX_PAGE_SIZE << order);
			d[i] = (e & ~child) | nf;
		} else {
			return -1;              /* owned 1 GiB leaf: unsupported */
		}
	}
	return 0;
}

struct ax_aspace *ax_aspace_clone(struct ax_aspace *parent)
{
	struct ax_aspace *as = ax_aspace_new();
	if (!as)
		return NULL;
	for (int i = 0; i < KERNEL_FIRST_SLOT; i++) {
		uint64_t e = parent->root[i];
		if (!(e & AX_PTE_P))
			continue;
		uint64_t nt = alloc_table();
		if (!nt)
			goto fail;
		as->root[i] = (e & ~ax_pte_get_phys(e, 0)) | nt;
		if (clone_table(nt, ax_pte_get_phys(e, 0), 3))
			goto fail;
	}
	return as;
fail:
	ax_aspace_destroy(as);
	return NULL;
}

void ax_aspace_switch(struct ax_aspace *as)
{
	if (as == current_as)
		return;
	/* TODO W05's mm_cpu.c may provide the CR3 write; kept local until then. */
	__asm__ volatile("mov %0, %%cr3" : : "r"(as->root_phys) : "memory");
	current_as = as;
}
