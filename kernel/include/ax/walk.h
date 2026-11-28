/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/walk.h - x86-64 4-level page-table walker and PTE encoding (T005, L04-W01).
 *
 * Pure code: stdint only, no hardware access, no globals, no TLB handling.
 * Every memory access goes through the callbacks in struct ax_walk_ops, so the
 * same code runs in the kernel (HHDM, PMM or early allocator) and in host tests
 * (a fake physical memory arena). The caller flushes TLBs; the walker never does.
 * 5-level paging is not supported yet.
 *
 * Levels: 4 = PML4, 3 = PDPT, 2 = PD, 1 = PT. A leaf at level 1 maps 4 KiB,
 * level 2 maps 2 MiB (PS), level 3 maps 1 GiB (PS). `level` arguments below
 * always name the LEAF size: 1 = 4K, 2 = 2M, 3 = 1G.
 *
 * Errors are negative errno values (AX_WERR_*).
 */
#ifndef AX_WALK_H
#define AX_WALK_H

#include <stdint.h>
#include <ax/pte.h>   /* AX_PTE_* bits and encoders */

/* errno compatible results (values match Linux/POSIX errno). */
#define AX_WERR_NOENT   (-2)    /* nothing mapped there */
#define AX_WERR_NOMEM   (-12)   /* alloc_table failed */
#define AX_WERR_EXIST   (-17)   /* something is already mapped there */
#define AX_WERR_INVAL   (-22)   /* bad argument, or a huge page is in the way and SPLIT not given */

/* Walk option flags. */
#define AX_WALK_SPLIT    (1u << 0)  /* allowed to split a huge page that is in the way */
#define AX_WALK_REPLACE  (1u << 1)  /* ax_walk_map: overwrite an existing leaf of the same size */

/* ---- walker ---- */
struct ax_walk_ops {
	/* Pointer through which the 4 KiB table at `phys` can be read and written. */
	void *(*phys_to_virt)(uint64_t phys, void *ctx);
	/* Give one 4 KiB page-aligned page in *phys. Return 0 or AX_WERR_NOMEM.
	 * The walker zeroes it, so the page need not be zeroed. */
	int (*alloc_table)(uint64_t *phys, void *ctx);
	void *ctx;
};

/* Gives a table page back (used by ax_walk_map_reclaim and ax_walk_prune). */
typedef void (*ax_walk_free_fn)(uint64_t phys, void *ctx);

struct ax_walk_result {
	int      level;      /* leaf level: 1 = 4K, 2 = 2M, 3 = 1G */
	uint64_t pte;        /* raw leaf entry */
	uint64_t phys;       /* physical address of `virt` itself (page base + offset) */
	uint64_t page_phys;  /* base of the leaf page */
	uint64_t flags;      /* logical AX_PTE_* flags of the leaf */
};

/* Translate. 0 and *out filled, or AX_WERR_NOENT, or AX_WERR_INVAL (non canonical). */
int ax_walk_lookup(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		   struct ax_walk_result *out);

/* Map ONE page of size `level` at virt -> phys. virt and phys must be aligned to
 * that size, virt canonical, phys < 2^52. flags are logical AX_PTE_*; P is added.
 * Missing tables are allocated (P|W, plus U when flags has U; existing tables
 * gain U if needed). Fails with AX_WERR_EXIST if the slot is taken, unless
 * AX_WALK_REPLACE and the slot holds a leaf of the same size. A huge page that
 * covers virt gives AX_WERR_EXIST, or is split first when AX_WALK_SPLIT is set.
 * On AX_WERR_NOMEM, empty tables already linked stay (harmless). */
int ax_walk_map(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		uint64_t phys, uint64_t flags, int level, unsigned opts);

/* Like ax_walk_map, but with AX_WALK_REPLACE at level 2/3 an EMPTY table (all 512 entries
 * zero) in the slot is freed through `free` and replaced by the huge leaf, so a region
 * once used with 4K pages can become 2M/1G again. A table with any live entry still gives
 * AX_WERR_EXIST. free == NULL behaves exactly like ax_walk_map. */
int ax_walk_map_reclaim(const struct ax_walk_ops *ops, ax_walk_free_fn free, uint64_t root_phys,
			uint64_t virt, uint64_t phys, uint64_t flags, int level, unsigned opts);

/* Remove ONE leaf of size `level` at virt, returning the old entry in *old (may be NULL).
 * AX_WERR_NOENT if unmapped. A larger huge page covering virt gives AX_WERR_INVAL,
 * or is split first with AX_WALK_SPLIT (then only the requested page goes).
 * Tables are never freed. The caller must flush the TLB. */
int ax_walk_unmap(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		  int level, unsigned opts, uint64_t *old);

/* flags = (flags | set) & ~clear on one existing leaf of size `level`. Same
 * splitting rule as unmap. A/D bits and the address are preserved. set and
 * clear may only contain AX_PTE_* flags other than A/D; P cannot be cleared
 * (use unmap). W^X policy is NOT enforced here (callers do). */
int ax_walk_protect(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		    int level, uint64_t set, uint64_t clear, unsigned opts);

/* Free empty tables on the path to virt, bottom up, clearing their parent entries
 * (the root is never freed) through `free` (NULL: does nothing, returns 0). Returns the number
 * of tables freed. Call after unmapping so the region can later be mapped huge.
 * The caller flushes the TLB (paging-structure caches). */
int ax_walk_prune(const struct ax_walk_ops *ops, ax_walk_free_fn free, uint64_t root_phys, uint64_t virt);

/* Split the huge page covering virt into 512 pages of the next smaller size, with
 * identical flags. AX_WERR_INVAL if virt is not covered by a huge page. */
int ax_walk_split(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt);

/* Largest leaf level (3, 2 or 1) usable to map `len` bytes at virt -> phys: both
 * aligned to the size and len >= size, and not above max_level. For the HUGE hint. */
int ax_walk_best_level(uint64_t virt, uint64_t phys, uint64_t len, int max_level);

#endif /* AX_WALK_H */
