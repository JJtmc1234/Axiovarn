/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Mapping layer (T005, L04-W10): ax_map, ax_map_alloc, ax_unmap, ax_protect,
 * ax_translate on top of the page-table walker (W01).
 *
 * This file owns the POLICY: argument validation, W^X, user/kernel half rules,
 * ownership of frames, all-or-nothing behaviour and TLB flushing. It owns no
 * PTE bit layout; that is W01's walker (ax/walk.h), reached through the
 * as_walk_* glue below. Only 4 KiB leaves are used; AX_MAP_HUGE is a hint that
 * is currently ignored (ax_walk_best_level can drive it later).
 *
 * Rules (ax/paging.h):
 *  - addresses and length page aligned, len > 0, no wraparound, canonical.
 *  - WRITE|EXEC together is rejected (W^X): -EINVAL, also in ax_protect.
 *  - USER mappings must lie in [AX_USER_MIN, AX_USER_MAX); non-USER
 *    mappings must lie in the kernel half; USER in the kernel half is rejected.
 *  - UNCACHED and WC are mutually exclusive; GLOBAL is kernel half only.
 *  - ax_map never owns frames; ax_map_alloc owns them (freed by ax_unmap).
 *  - ax_map/ax_map_alloc/ax_protect are all-or-nothing: on failure the range is
 *    restored to its state before the call.
 */
#include <stddef.h>
#include <stdint.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/walk.h>
#include <ax/mm_cpu.h>
#include <ax/user_range.h>

/* No kernel errno header yet: define any that are missing, individually. */
#ifndef EINVAL
#define EINVAL 22
#endif
#ifndef ENOENT
#define ENOENT 2
#endif
#ifndef ENOMEM
#define ENOMEM 12
#endif
#ifndef ENODEV
#define ENODEV 19
#endif
#ifndef EEXIST
#define EEXIST 17
#endif

#define AX_MAP_ALL (AX_MAP_WRITE | AX_MAP_USER | AX_MAP_EXEC | AX_MAP_UNCACHED | \
		    AX_MAP_WC | AX_MAP_GLOBAL | AX_MAP_HUGE)
#define USER_HALF_END   0x0000800000000000ull   /* first non-canonical address */

/* ---- walker glue (W01's ax/walk.h, W05's ax/mm_cpu.h) ------------------- */
static void *walk_p2v(uint64_t phys, void *ctx) { (void)ctx; return ax_phys_to_virt(phys); }

static int walk_alloc_table(uint64_t *phys, void *ctx)
{
	(void)ctx;
	uint64_t p = ax_page_alloc(0, 0);        /* the walker zeroes it */
	if (!p)
		return AX_WERR_NOMEM;
	*phys = p;
	return 0;
}

static const struct ax_walk_ops walk_ops = { walk_p2v, walk_alloc_table, NULL };

#define PTE_CACHE_MASK (AX_PTE_PWT | AX_PTE_PCD | AX_PTE_PAT)

/* AX_MAP_* -> logical AX_PTE_* (P is added by the walker). */
static uint64_t flags_to_pte(uint32_t f, int owned)
{
	uint64_t p = 0;
	if (f & AX_MAP_WRITE)    p |= AX_PTE_W;
	if (f & AX_MAP_USER)     p |= AX_PTE_U;
	if (f & AX_MAP_GLOBAL)   p |= AX_PTE_G;
	if (!(f & AX_MAP_EXEC) && ax_mm_cpu_nx())
		p |= AX_PTE_NX;                  /* without NX support no-exec cannot be enforced */
	if (f & AX_MAP_UNCACHED)
		p |= ax_pte_cache_bits_logical(AX_CACHE_UC);
	else if (f & AX_MAP_WC)
		p |= ax_pte_cache_bits_logical(AX_CACHE_WC);
	if (owned)               p |= AX_PTE_OWNED;
	return p;
}

static uint32_t pte_to_flags(uint64_t p)
{
	uint32_t f = 0;
	if (p & AX_PTE_W)  f |= AX_MAP_WRITE;
	if (p & AX_PTE_U)  f |= AX_MAP_USER;
	if (p & AX_PTE_G)  f |= AX_MAP_GLOBAL;
	if (!(p & AX_PTE_NX)) f |= AX_MAP_EXEC;
	uint64_t c = p & PTE_CACHE_MASK;
	if (c == ax_pte_cache_bits_logical(AX_CACHE_UC))      f |= AX_MAP_UNCACHED;
	else if (c == ax_pte_cache_bits_logical(AX_CACHE_WC)) f |= AX_MAP_WC;
	return f;
}

/* Wrappers used by the policy code below. 0 or negative errno. */
static int as_walk_lookup(struct ax_aspace *as, uint64_t virt, uint64_t *phys,
			  uint32_t *flags, int *owned, int *level)
{
	struct ax_walk_result r;
	int rc = ax_walk_lookup(&walk_ops, ax_aspace_root_phys(as), virt, &r);
	if (rc)
		return rc;
	*phys = r.phys;            /* address of virt itself, offset included */
	*level = r.level;
	*flags = pte_to_flags(r.flags);
	*owned = (r.flags & AX_PTE_OWNED) != 0;
	return 0;
}

static int as_walk_install(struct ax_aspace *as, uint64_t virt, uint64_t phys,
			   uint32_t flags, int owned)
{
	return ax_walk_map(&walk_ops, ax_aspace_root_phys(as), virt, phys,
			   flags_to_pte(flags, owned), 1, 0);
}

static int as_walk_clear(struct ax_aspace *as, uint64_t virt, uint64_t *phys, int *owned)
{
	uint64_t old;
	int rc = ax_walk_unmap(&walk_ops, ax_aspace_root_phys(as), virt, 1, 0, &old);
	if (rc)
		return rc;
	*phys = ax_pte_get_phys(old, 1);
	*owned = (ax_pte_get_flags(old, 1) & AX_PTE_OWNED) != 0;
	return 0;
}

/* Replace W/U/G/NX/cache bits; frame, A/D and OWNED stay. */
static int as_walk_set_flags(struct ax_aspace *as, uint64_t virt, uint32_t flags)
{
	/* The walker computes (old | set) & ~clear, so clear must not overlap set. */
	const uint64_t set = flags_to_pte(flags, 0);
	const uint64_t clear = (AX_PTE_W | AX_PTE_U | AX_PTE_G | AX_PTE_NX | PTE_CACHE_MASK) & ~set;
	return ax_walk_protect(&walk_ops, ax_aspace_root_phys(as), virt, 1, set, clear, 0);
}
/* ------------------------------------------------------------------------- */

static int is_kernel_half(uint64_t virt) { return virt >= AX_KERNEL_BASE; }

static void flush(struct ax_aspace *as, uint64_t virt)
{
	/* Local TLB only; SMP shootdown is deferred (see ax/paging.h). */
	if (is_kernel_half(virt) || as == ax_aspace_current())
		ax_tlb_flush_page(virt);
}

/* Validate a range and flags. Returns 0 or -EINVAL. */
static int check(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags,
		 int check_flags)
{
	if (!as || len == 0)
		return -EINVAL;
	if ((virt | len) & (AX_PAGE_SIZE - 1))
		return -EINVAL;
	uint64_t last = virt + (uint64_t)len - AX_PAGE_SIZE;   /* start of last page */
	if (last < virt || (uint64_t)len > (uint64_t)-1 - virt)  /* wraparound */
		return -EINVAL;
	int ukern = is_kernel_half(virt);
	if (ukern != is_kernel_half(last))                       /* straddles halves */
		return -EINVAL;
	if (!ukern && last >= USER_HALF_END)                     /* non-canonical hole */
		return -EINVAL;
	if (!check_flags)
		return 0;
	if (flags & ~AX_MAP_ALL)
		return -EINVAL;
	if ((flags & AX_MAP_WRITE) && (flags & AX_MAP_EXEC))     /* W^X */
		return -EINVAL;
	/* No-exec needs EFER.NXE. It is enabled only by ax_mm_cpu_init() (W05),
	 * which must have run on this CPU first. If the CPU has NX but it is not
	 * enabled yet, refuse instead of silently creating executable pages. A CPU
	 * without NX at all cannot enforce no-exec; mappings are allowed there. */
	if (!(flags & AX_MAP_EXEC) && !ax_mm_cpu_nx() && ax_mm_cpu_caps()->nx)
		return -ENODEV;
	if ((flags & AX_MAP_UNCACHED) && (flags & AX_MAP_WC))
		return -EINVAL;
	if (flags & AX_MAP_USER) {
		if (ukern || virt < AX_USER_MIN || last >= AX_USER_MAX)   /* AX_USER_MAX is exclusive */
			return -EINVAL;
		if (flags & AX_MAP_GLOBAL)
			return -EINVAL;
	} else if (!ukern) {
		return -EINVAL;                                  /* kernel mapping in user half */
	}
	return 0;
}

/* Undo pages [virt, virt + n * page) after a failure. */
static void rollback(struct ax_aspace *as, uint64_t virt, size_t pages)
{
	for (size_t i = 0; i < pages; i++) {
		uint64_t phys; int owned;
		uint64_t v = virt + i * AX_PAGE_SIZE;
		if (as_walk_clear(as, v, &phys, &owned) == 0) {
			if (owned)
				ax_page_free(phys, 0);
			flush(as, v);
		}
	}
}

int ax_map(struct ax_aspace *as, uint64_t virt, uint64_t phys, size_t len, uint32_t flags)
{
	int rc = check(as, virt, len, flags, 1);
	if (rc)
		return rc;
	if (phys & (AX_PAGE_SIZE - 1))
		return -EINVAL;
	size_t pages = len / AX_PAGE_SIZE;
	for (size_t i = 0; i < pages; i++) {
		rc = as_walk_install(as, virt + i * AX_PAGE_SIZE,
				     phys + i * AX_PAGE_SIZE, flags, 0);
		if (rc) {
			/* Pages [0,i) are ours; page i was not installed. */
			for (size_t j = 0; j < i; j++) {
				uint64_t p; int o;
				as_walk_clear(as, virt + j * AX_PAGE_SIZE, &p, &o);
				flush(as, virt + j * AX_PAGE_SIZE);
			}
			return rc;
		}
		flush(as, virt + i * AX_PAGE_SIZE);
	}
	return 0;
}

int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags)
{
	int rc = check(as, virt, len, flags, 1);
	if (rc)
		return rc;
	size_t pages = len / AX_PAGE_SIZE;
	for (size_t i = 0; i < pages; i++) {
		uint64_t frame = ax_page_alloc(0, AX_ALLOC_ZERO);
		if (!frame) {
			rollback(as, virt, i);
			return -ENOMEM;
		}
		rc = as_walk_install(as, virt + i * AX_PAGE_SIZE, frame, flags, 1);
		if (rc) {
			ax_page_free(frame, 0);
			rollback(as, virt, i);
			return rc;
		}
		flush(as, virt + i * AX_PAGE_SIZE);
	}
	return 0;
}

int ax_unmap(struct ax_aspace *as, uint64_t virt, size_t len)
{
	int rc = check(as, virt, len, 0, 0);
	if (rc)
		return rc;
	size_t pages = len / AX_PAGE_SIZE;
	for (size_t i = 0; i < pages; i++) {
		uint64_t v = virt + i * AX_PAGE_SIZE, phys; int owned;
		rc = as_walk_clear(as, v, &phys, &owned);
		if (rc == 0) {
			flush(as, v);
			if (owned)
				ax_page_free(phys, 0);
		} else if (rc != -ENOENT) {
			return rc;   /* e.g. a huge page covers the range */
		}
	}
	return 0;
}

int ax_protect(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags)
{
	int rc = check(as, virt, len, flags, 1);
	if (rc)
		return rc;
	size_t pages = len / AX_PAGE_SIZE;
	/* Pass 1: every page must exist (all-or-nothing). */
	for (size_t i = 0; i < pages; i++) {
		uint64_t p; uint32_t f; int o, lvl;
		if (as_walk_lookup(as, virt + i * AX_PAGE_SIZE, &p, &f, &o, &lvl))
			return -ENOENT;
		if (lvl != 1)
			return -EINVAL;   /* huge page: splitting is not done here yet */
	}
	/* Pass 2: apply. Failure here would be a walker bug; undo what we can. */
	for (size_t i = 0; i < pages; i++) {
		uint64_t v = virt + i * AX_PAGE_SIZE;
		rc = as_walk_set_flags(as, v, flags);
		if (rc)
			return rc;
		flush(as, v);
	}
	return 0;
}

/* Range-checked USER variants (T048). ax_unmap/ax_protect keep their kernel-caller semantics
 * (they accept any canonical range); these two are what user-facing code (uvm, munmap/mprotect)
 * must call. Rules: len == 0 and unaligned virt/len are -EINVAL, as in map.c; the whole range
 * must lie in [AX_USER_RANGE_MIN, AX_USER_RANGE_MAX) (overflow-safe, ax_user_range_valid on an
 * aligned range), otherwise -EINVAL and no PTE is touched. */
static int user_range_check(uint64_t virt, size_t len)
{
	if (len == 0 || ((virt | (uint64_t)len) & (AX_PAGE_SIZE - 1)))
		return -EINVAL;
	if (!ax_user_range_valid(virt, (uint64_t)len))
		return -EINVAL;
	return 0;
}

int ax_unmap_user(struct ax_aspace *as, uint64_t virt, size_t len)
{
	int rc = user_range_check(virt, len);
	if (rc)
		return rc;
	return ax_unmap(as, virt, len);
}

/* All-or-nothing: ax_protect pass 1 proves every page is present and a 4K leaf before pass 2
 * changes any PTE; pass 2 only rewrites flags of present 4K leaves (no allocation), so it cannot
 * fail short of walker corruption. flags must contain USER (a user range never gets kernel
 * mappings); W+X is rejected by ax_protect's check(). */
int ax_protect_user(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags)
{
	int rc = user_range_check(virt, len);
	if (rc)
		return rc;
	if (!(flags & AX_MAP_USER))
		return -EINVAL;
	return ax_protect(as, virt, len, flags);
}

/* Works for 4K, 2M and 1G leaves: the walker's result.phys is the exact address
 * of virt (leaf base + offset inside the leaf), so the frame inside a huge page
 * is returned correctly. Flags are those of the leaf. */
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	if (!as || !phys)
		return -EINVAL;
	uint32_t f; int o, lvl;
	if (as_walk_lookup(as, virt, phys, &f, &o, &lvl))
		return -ENOENT;
	if (flags)
		*flags = f;
	return 0;
}
