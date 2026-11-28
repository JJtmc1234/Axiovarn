/* SPDX-License-Identifier: GPL-3.0-only */
/* 4-level page-table walker (T005, L04-W01). Pure: see ax/walk.h. */
#include <stddef.h>
#include <ax/walk.h>

#define PHYS_LIMIT (1ull << 52)
#define NO_PTES 512

static int canonical(uint64_t v)
{
	uint64_t top = v >> 47;           /* bits 63..47 must all be equal */
	return top == 0 || top == 0x1FFFF;
}

static unsigned idx(uint64_t virt, int level)
{
	return (unsigned)((virt >> (12 + 9 * (level - 1))) & (NO_PTES - 1));
}

static uint64_t *table(const struct ax_walk_ops *ops, uint64_t phys)
{
	return ops->phys_to_virt(phys, ops->ctx);
}

static void zero_table(uint64_t *t)
{
	for (int i = 0; i < NO_PTES; i++)
		t[i] = 0;
}

static int table_empty(const uint64_t *t)
{
	for (int i = 0; i < NO_PTES; i++)
		if (t[i])
			return 0;
	return 1;
}

static int check_args(uint64_t virt, int level)
{
	if (level < 1 || level > 3)
		return AX_WERR_INVAL;
	if (!canonical(virt) || (virt & (ax_pte_size(level) - 1)))
		return AX_WERR_INVAL;
	return 0;
}

/* Replace the huge leaf *ent (found at `level`, 2 or 3) by a table of 512 leaves one size down. */
static int split_entry(const struct ax_walk_ops *ops, uint64_t *ent, int level)
{
	uint64_t old = *ent;
	uint64_t tphys;
	int rc = ops->alloc_table(&tphys, ops->ctx);
	if (rc)
		return AX_WERR_NOMEM;
	if ((tphys & (AX_PAGE_SIZE_4K - 1)) || tphys >= PHYS_LIMIT)
		return AX_WERR_INVAL;

	int sub = level - 1;
	uint64_t base = ax_pte_get_phys(old, level);
	uint64_t flags = ax_pte_get_flags(old, level);
	uint64_t step = ax_pte_size(sub);
	uint64_t *t = table(ops, tphys);
	for (int i = 0; i < NO_PTES; i++)
		t[i] = ax_pte_make(base + (uint64_t)i * step, flags, sub);
	*ent = ax_pte_make_table(tphys, (flags & AX_PTE_U) != 0);
	return 0;
}

int ax_walk_lookup(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		   struct ax_walk_result *out)
{
	if (!canonical(virt))
		return AX_WERR_INVAL;
	uint64_t tphys = root_phys;
	for (int level = 4; level >= 1; level--) {
		uint64_t pte = table(ops, tphys)[idx(virt, level)];
		if (!ax_pte_is_present(pte))
			return AX_WERR_NOENT;
		if (level == 4 && (pte & AX_PTE_PS))
			return AX_WERR_INVAL;      /* reserved bit set: corrupt table */
		if (level == 1 || ax_pte_is_huge(pte, level)) {
			uint64_t size = ax_pte_size(level);
			if (out) {
				out->level = level;
				out->pte = pte;
				out->page_phys = ax_pte_get_phys(pte, level);
				out->phys = out->page_phys | (virt & (size - 1));
				out->flags = ax_pte_get_flags(pte, level);
			}
			return 0;
		}
		tphys = ax_pte_get_phys(pte, 0);
	}
	return AX_WERR_NOENT;   /* not reached */
}

int ax_walk_map_reclaim(const struct ax_walk_ops *ops, ax_walk_free_fn free, uint64_t root_phys,
			uint64_t virt, uint64_t phys, uint64_t flags, int level, unsigned opts)
{
	int rc = check_args(virt, level);
	if (rc)
		return rc;
	uint64_t size = ax_pte_size(level);
	if ((phys & (size - 1)) || phys >= PHYS_LIMIT)
		return AX_WERR_INVAL;
	if (flags & ~AX_PTE_FLAGS_ALL)
		return AX_WERR_INVAL;

	int user = (flags & AX_PTE_U) != 0;
	uint64_t tphys = root_phys;
	for (int l = 4; l > level; l--) {
		uint64_t *ent = &table(ops, tphys)[idx(virt, l)];
		if (!ax_pte_is_present(*ent)) {
			uint64_t np;
			if (ops->alloc_table(&np, ops->ctx))
				return AX_WERR_NOMEM;
			if ((np & (AX_PAGE_SIZE_4K - 1)) || np >= PHYS_LIMIT)
				return AX_WERR_INVAL;
			zero_table(table(ops, np));
			*ent = ax_pte_make_table(np, user);
		} else if (ax_pte_is_huge(*ent, l)) {
			if (!(opts & AX_WALK_SPLIT))
				return AX_WERR_EXIST;
			rc = split_entry(ops, ent, l);
			if (rc)
				return rc;
		} else if (l == 4 && (*ent & AX_PTE_PS)) {
			return AX_WERR_INVAL;
		}
		if (user && !(*ent & AX_PTE_U))
			*ent |= AX_PTE_U;
		tphys = ax_pte_get_phys(*ent, 0);
	}

	uint64_t *ent = &table(ops, tphys)[idx(virt, level)];
	if (ax_pte_is_present(*ent)) {
		int leaf = (level == 1) || ax_pte_is_huge(*ent, level);
		if (!(opts & AX_WALK_REPLACE))
			return AX_WERR_EXIST;
		if (!leaf) {
			/* A table where a huge leaf is wanted: only an empty one may go. */
			uint64_t old_t = ax_pte_get_phys(*ent, 0);
			if (!free || !table_empty(table(ops, old_t)))
				return AX_WERR_EXIST;
			*ent = 0;
			free(old_t, ops->ctx);
		}
	}
	*ent = ax_pte_make(phys, flags | AX_PTE_P, level);
	return 0;
}

int ax_walk_map(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		uint64_t phys, uint64_t flags, int level, unsigned opts)
{
	return ax_walk_map_reclaim(ops, NULL, root_phys, virt, phys, flags, level, opts);
}

/* Find the leaf entry of exactly size `level` covering virt; splits bigger huge pages if allowed. */
static int find_leaf(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		     int level, unsigned opts, uint64_t **entp)
{
	int rc = check_args(virt, level);
	if (rc)
		return rc;
	uint64_t tphys = root_phys;
	for (int l = 4; l >= level; l--) {
		uint64_t *ent = &table(ops, tphys)[idx(virt, l)];
		if (!ax_pte_is_present(*ent))
			return AX_WERR_NOENT;
		if (l == 4 && (*ent & AX_PTE_PS))
			return AX_WERR_INVAL;
		if (l == level) {
			if (l != 1 && !ax_pte_is_huge(*ent, l))
				return AX_WERR_INVAL;      /* a table: caller asked for a bigger size than mapped */
			*entp = ent;
			return 0;
		}
		if (ax_pte_is_huge(*ent, l)) {
			if (!(opts & AX_WALK_SPLIT))
				return AX_WERR_INVAL;
			rc = split_entry(ops, ent, l);
			if (rc)
				return rc;
		}
		tphys = ax_pte_get_phys(*ent, 0);
	}
	return AX_WERR_NOENT;
}

int ax_walk_unmap(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		  int level, unsigned opts, uint64_t *old)
{
	uint64_t *ent;
	int rc = find_leaf(ops, root_phys, virt, level, opts, &ent);
	if (rc)
		return rc;
	if (old)
		*old = *ent;
	*ent = 0;
	return 0;
}

int ax_walk_protect(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt,
		    int level, uint64_t set, uint64_t clear, unsigned opts)
{
	if (((set | clear) & ~AX_PTE_FLAGS_ALL) || ((set | clear) & (AX_PTE_A | AX_PTE_D)) ||
	    (clear & AX_PTE_P))
		return AX_WERR_INVAL;
	uint64_t *ent;
	int rc = find_leaf(ops, root_phys, virt, level, opts, &ent);
	if (rc)
		return rc;
	uint64_t flags = ax_pte_get_flags(*ent, level);
	uint64_t keep = flags & (AX_PTE_A | AX_PTE_D);
	flags = ((flags | set) & ~clear & ~(AX_PTE_A | AX_PTE_D)) | keep;
	*ent = ax_pte_make(ax_pte_get_phys(*ent, level), flags, level);
	return 0;
}

int ax_walk_split(const struct ax_walk_ops *ops, uint64_t root_phys, uint64_t virt)
{
	if (!canonical(virt))
		return AX_WERR_INVAL;
	uint64_t tphys = root_phys;
	for (int l = 4; l >= 2; l--) {
		uint64_t *ent = &table(ops, tphys)[idx(virt, l)];
		if (!ax_pte_is_present(*ent))
			return AX_WERR_INVAL;
		if (ax_pte_is_huge(*ent, l))
			return split_entry(ops, ent, l);
		tphys = ax_pte_get_phys(*ent, 0);
	}
	return AX_WERR_INVAL;
}

int ax_walk_best_level(uint64_t virt, uint64_t phys, uint64_t len, int max_level)
{
	for (int l = max_level > 3 ? 3 : max_level; l >= 2; l--) {
		uint64_t s = ax_pte_size(l);
		if (len >= s && !(virt & (s - 1)) && !(phys & (s - 1)))
			return l;
	}
	return 1;
}

int ax_walk_prune(const struct ax_walk_ops *ops, ax_walk_free_fn free, uint64_t root_phys, uint64_t virt)
{
	if (!free || !canonical(virt))
		return 0;
	uint64_t tphys[5];     /* tphys[l]: the level-l table on the path (l = 4 is the root) */
	uint64_t *link[5];     /* link[l]: entry in tphys[l] that points to tphys[l - 1] */
	int bottom = 4;
	tphys[4] = root_phys;
	for (int l = 4; l >= 2; l--) {
		link[l] = &table(ops, tphys[l])[idx(virt, l)];
		if (!ax_pte_is_present(*link[l]) || ax_pte_is_huge(*link[l], l))
			break;
		tphys[l - 1] = ax_pte_get_phys(*link[l], 0);
		bottom = l - 1;
	}
	int freed = 0;
	for (int l = bottom; l <= 3; l++) {
		if (!table_empty(table(ops, tphys[l])))
			break;
		*link[l + 1] = 0;
		free(tphys[l], ops->ctx);
		freed++;
	}
	return freed;
}
