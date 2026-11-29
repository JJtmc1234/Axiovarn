/* SPDX-License-Identifier: GPL-3.0-only */
/* Early MMIO / ACPI-table mapper. See ax/mmio.h. Owner: L04-W06.
 * Walks the live CR3 through the HHDM; new table levels come from early_alloc. */
#include <ax/mmio.h>
#include <ax/early_alloc.h>
#include <ax/paging.h>
#include <ax/mm_cpu.h>
#include <ax/mmio_limit.h>
#include <ax/log.h>

/* T042 follow-up (L04-W03): the first MMIO mapping (LAPIC) must not sit at a known address. ax_mmio_init moves the bump pointer to a
 * random page-aligned offset inside the LOWER half of the 64 GiB window (23 bits; mm_nx_test uses the last two pages of the window,
 * so the offset stays below half). It needs the RNG seeded (kmain runs random_boot_init before arch_init since eb94c979): if
 * rng_get_bytes fails (unseeded or weak, e.g. TCG qemu64) the offset stays 0 and ONE log line says so, without any offset or address.
 * Pinned to 0 (no RNG reference) for host builds and with -DAX_MMIO_NO_RAND=1 (control build of tests/qemu/mmio-rand.sh). */
#if !defined(AX_MMIO_RAND)
#if defined(AX_HOST_TEST) || defined(AX_MMIO_NO_RAND)
#define AX_MMIO_RAND 0
#else
#define AX_MMIO_RAND 1
#endif
#endif
#if AX_MMIO_RAND
#include <ax/random.h>
#endif

#define PTE_P    (1ull << 0)
#define PTE_RW   (1ull << 1)
#define PTE_PWT  (1ull << 3)
#define PTE_PCD  (1ull << 4)
#define PTE_PS   (1ull << 7)
#define PTE_NX   (1ull << 63)
#define PTE_ADDR 0x000FFFFFFFFFF000ull
#define PAGE     4096ull
#define MAX_MAPS 64

#define MSR_EFER 0xC0000080u
#define EFER_NXE (1ull << 11)

struct map_rec {
	uint64_t phys;    /* page aligned */
	uint64_t va;      /* page aligned */
	uint64_t pages;
	uint32_t refs;
	uint8_t  ro;      /* 1 = read-only WB mapping, 0 = uncached MMIO */
};

static uint64_t hhdm;
static int ready;
static uint64_t va_next = AX_MMIO_BASE;
static struct map_rec recs[MAX_MAPS];
static unsigned nrecs;

static inline uint64_t read_cr3(void)
{
	uint64_t v;
	__asm__ volatile("mov %%cr3, %0" : "=r"(v));
	return v;
}

static inline void invlpg(uint64_t va)
{
	__asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
}

static inline int nx_enabled(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_EFER));
	return (lo & EFER_NXE) != 0;
}

static inline uint64_t *tbl(uint64_t phys)
{
	return (uint64_t *)(uintptr_t)(hhdm + (phys & PTE_ADDR));
}

/* Walk to the 4 KiB PTE for va. create: allocate missing levels from the early
 * pool. Returns NULL if absent (create == 0), out of pages, or a huge page is in
 * the way. */
static uint64_t *walk(uint64_t va, int create)
{
	uint64_t *t = tbl(read_cr3());
	for (int lvl = 3; lvl > 0; lvl--) {
		uint64_t *e = &t[(va >> (12 + 9 * lvl)) & 511];
		if (!(*e & PTE_P)) {
			if (!create)
				return 0;
			uint64_t pg = ax_early_alloc_page();
			if (!pg) {
				ax_log(AX_LOG_ERR, "mmio: out of early page-table pages");
				return 0;
			}
			*e = pg | PTE_P | PTE_RW;
		} else if (*e & PTE_PS) {
			ax_log(AX_LOG_ERR, "mmio: huge page at level %d covers va 0x%llx", lvl + 1,
			       (unsigned long long)va);
			return 0;
		}
		t = tbl(*e);
	}
	return &t[(va >> 12) & 511];
}

/* 1 if the HHDM maps va (any page size) with the present bit. */
static int hhdm_present(uint64_t va)
{
	uint64_t *t = tbl(read_cr3());
	for (int lvl = 3; lvl >= 0; lvl--) {
		uint64_t e = t[(va >> (12 + 9 * lvl)) & 511];
		if (!(e & PTE_P))
			return 0;
		if (lvl == 0 || (lvl <= 2 && (e & PTE_PS)))
			return 1;
		t = tbl(e);
	}
	return 0;
}

void ax_mmio_init(uint64_t hhdm_offset)
{
	hhdm = hhdm_offset;
	ready = 1;
#if AX_MMIO_RAND
	{
		uint64_t r = 0;

		if (nrecs == 0 && va_next == AX_MMIO_BASE) {
			if (rng_get_bytes(&r, sizeof r) == 0)
				va_next += (r % ((AX_MMIO_SIZE / 2) / PAGE)) * PAGE;
			else
				ax_log(AX_LOG_WARN, "mmio: RNG not seeded, MMIO window start not randomised");
		}
		r = 0;
		__asm__ volatile("" : : "r"(r) : "memory");   /* keep the wipe */
	}
#endif
}

static struct map_rec *find_rec(uint64_t first, uint64_t npages, int ro)
{
	for (unsigned i = 0; i < nrecs; i++) {
		struct map_rec *r = &recs[i];
		if (r->ro == ro && first >= r->phys && first + npages * PAGE <= r->phys + r->pages * PAGE)
			return r;
	}
	return 0;
}

static void *do_map(uint64_t phys, size_t len, int ro)
{
	if (!ready) {
		ax_log(AX_LOG_ERR, "mmio: map before ax_mmio_init");
		return 0;
	}
	if (len == 0)
		return 0;
	uint64_t end = phys + (uint64_t)len;
	if (!ax_mmio_range_ok(phys, (uint64_t)len, ax_mm_cpu_caps()->phys_bits)) {
		ax_log(AX_LOG_ERR, "mmio: bad range phys=0x%llx len=0x%llx", (unsigned long long)phys,
		       (unsigned long long)len);
		return 0;
	}
	uint64_t first = phys & ~(PAGE - 1);
	uint64_t npages = (end - first + PAGE - 1) / PAGE;
	uint64_t off = phys - first;

	struct map_rec *r = find_rec(first, npages, ro);
	if (r) {
		r->refs++;
		return (void *)(uintptr_t)(r->va + (first - r->phys) + off);
	}
	if (nrecs >= MAX_MAPS) {
		ax_log(AX_LOG_ERR, "mmio: mapping table full");
		return 0;
	}
	if (va_next + npages * PAGE > AX_MMIO_BASE + AX_MMIO_SIZE) {
		ax_log(AX_LOG_ERR, "mmio: MMIO region exhausted");
		return 0;
	}

	uint64_t attrs = ro ? PTE_P : (PTE_P | PTE_RW | PTE_PWT | PTE_PCD);
	if (nx_enabled())
		attrs |= PTE_NX;
	uint64_t va = va_next;
	for (uint64_t i = 0; i < npages; i++) {
		uint64_t *pte = walk(va + i * PAGE, 1);
		if (!pte) {
			while (i--) {   /* roll back */
				uint64_t *q = walk(va + i * PAGE, 0);
				if (q) {
					*q = 0;
					invlpg(va + i * PAGE);
				}
			}
			return 0;
		}
		*pte = (first + i * PAGE) | attrs;
		invlpg(va + i * PAGE);
	}
	va_next += npages * PAGE;
	recs[nrecs++] = (struct map_rec){ .phys = first, .va = va, .pages = npages, .refs = 1, .ro = (uint8_t)ro };
	return (void *)(uintptr_t)(va + off);
}

void *ax_mmio_map(uint64_t phys, size_t len)
{
	return do_map(phys, len, 0);
}

static void do_unmap(uint64_t virt, size_t len, int ro)
{
	uint64_t first = virt & ~(PAGE - 1);
	uint64_t end = virt + (uint64_t)len;
	if (len == 0 || end < virt) {
		return;
	}
	uint64_t npages = (end - first + PAGE - 1) / PAGE;
	for (unsigned i = 0; i < nrecs; i++) {
		struct map_rec *r = &recs[i];
		if (r->ro != ro || first < r->va || first + npages * PAGE > r->va + r->pages * PAGE)
			continue;
		if (--r->refs)
			return;
		for (uint64_t p = 0; p < r->pages; p++) {
			uint64_t *pte = walk(r->va + p * PAGE, 0);
			if (pte) {
				*pte = 0;
				invlpg(r->va + p * PAGE);
			}
		}
		*r = recs[--nrecs];
		return;
	}
	ax_log(AX_LOG_WARN, "mmio: unmap of unknown range va=0x%llx len=0x%llx", (unsigned long long)virt,
	       (unsigned long long)len);
}

void ax_mmio_unmap(void *virt, size_t len)
{
	do_unmap((uint64_t)(uintptr_t)virt, len, 0);
}

const void *ax_phys_map_ro(uint64_t phys, size_t len)
{
	if (!ready || len == 0)
		return 0;
	uint64_t end = phys + (uint64_t)len;
	if (!ax_mmio_range_ok(phys, (uint64_t)len, ax_mm_cpu_caps()->phys_bits))
		return 0;
	uint64_t first = phys & ~(PAGE - 1);
	uint64_t npages = (end - first + PAGE - 1) / PAGE;
	/* Only consult the HHDM for a range whose HHDM address stays below the MMIO
	 * region; a huge phys would wrap hhdm+phys into the low half. */
	int all = end <= AX_MMIO_BASE - hhdm;
	for (uint64_t i = 0; i < npages && all; i++)
		all = hhdm_present(hhdm + first + i * PAGE);
	if (all)
		return (const void *)(uintptr_t)(hhdm + phys);
	return do_map(phys, len, 1);
}

void ax_phys_unmap_ro(const void *virt, size_t len)
{
	uint64_t v = (uint64_t)(uintptr_t)virt;
	if (v < AX_MMIO_BASE || v >= AX_MMIO_BASE + AX_MMIO_SIZE)
		return;   /* an HHDM address: nothing to release */
	do_unmap(v, len, 1);
}
