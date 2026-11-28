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
 * The "active space" (what CR3 holds) is per CPU: one slot per CPU, see ACTIVE_SLOT below.
 * A NULL slot means unknown/kernel (a fresh AP): ax_aspace_current() reports the kernel
 * space and the first ax_aspace_switch_cpu() always writes CR3.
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

/* Where the calling CPU's active space lives.
 *  - AX_HOST_TEST: a fake array indexed by a settable fake cpu number, and a fake CR3 write.
 *  - AX_ASPACE_PERCPU: the percpu block field (L04-W02 percpu3, `active_aspace`; defined once percpu is on main).
 *  - default: one static, valid while only the BSP runs mm code (what main did before). */
#if defined(AX_HOST_TEST)
extern uint32_t ax_host_cpu(void);
extern struct ax_aspace *ax_host_active_slot[];
extern void ax_host_cr3_write(uint64_t root_phys);
extern uint64_t ax_host_cr3_read(void);
#define ax_read_cr3 ax_host_cr3_read   /* cpu.h's is a privileged instruction */
#define ACTIVE_SLOT()  (&ax_host_active_slot[ax_host_cpu()])
#define CR3_WRITE(v)   ax_host_cr3_write(v)
#else
#if defined(AX_ASPACE_PERCPU)
#include <ax/percpu.h>
#define ACTIVE_SLOT()  (&ax_percpu()->active_aspace)
#else
static struct ax_aspace *boot_active;
#define ACTIVE_SLOT()  (&boot_active)
#endif
#define CR3_WRITE(v)   __asm__ volatile("mov %0, %%cr3" : : "r"(v) : "memory")
#endif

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
	__atomic_store_n(ACTIVE_SLOT(), &kernel_as, __ATOMIC_RELAXED);
	return 0;
}

struct ax_aspace *ax_aspace_kernel(void) { return &kernel_as; }
struct ax_aspace *ax_aspace_current(void)
{
	struct ax_aspace *a = __atomic_load_n(ACTIVE_SLOT(), __ATOMIC_RELAXED);
	return a ? a : &kernel_as;
}
struct ax_aspace *ax_aspace_active(void) { return ax_aspace_current(); }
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
	/* Only THIS CPU's slot is checked. Caller guarantee for the other CPUs: see ax/paging.h
	 * (a per-space active_cpus mask would go here once lazy CR3 / TLB shootdown exist). */
	if (as == __atomic_load_n(ACTIVE_SLOT(), __ATOMIC_RELAXED))
		ax_panic("ax_aspace_destroy: space is active on this CPU");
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

/* Called by schedule() with IF=0 and scheduler locks held: it must not allocate, print, take or spin on
 * any lock, sleep, touch user memory or panic; it reads only as->root_phys. The slot is written ONLY here,
 * by its own CPU, BEFORE the CR3 write; other CPUs may read it (TLB shootdown) with a relaxed atomic load. */
void ax_aspace_switch_cpu(struct ax_aspace *as)
{
	struct ax_aspace **slot = ACTIVE_SLOT();
	if (!as)
		as = &kernel_as;
	if (__atomic_load_n(slot, __ATOMIC_RELAXED) == as)
		return;
	/* Publish FIRST, then load CR3 (W05's shootdown design): a remote CPU changing a PTE of `as` between the
	 * two sees the new slot and sends a (possibly spurious) IPI; the other order could skip it and leave a
	 * stale translation. The barrier keeps the compiler from sinking the store below the CR3 write. */
	__atomic_store_n(slot, as, __ATOMIC_RELAXED);
	__asm__ volatile("" ::: "memory");
	/* TODO W05's mm_cpu.c may provide the CR3 write; kept local until then. */
	CR3_WRITE(as->root_phys);
}

void ax_aspace_switch(struct ax_aspace *as) { ax_aspace_switch_cpu(as); }
