/* SPDX-License-Identifier: GPL-3.0-only */
/* uvm.c - user brk / anonymous mmap / munmap bookkeeping (T048). Policy: see ax/uvm.h. UNVERIFIED until run in QEMU.
 * Memory only via ax_map_alloc (OWNED frames, zeroed); ax_unmap_user only on ranges that lie inside our own regions
 * or the brk area; ax_translate is read only. No locks, no allocation, never sleeps. */
#include <ax/uvm.h>
#include <ax/paging.h>
#include <ax/user_range.h>
#include <ax/abi_types.h>
#include <ax/syscall.h>
#include <ax/mm_cpu.h>
#include <ax/log.h>

#define PG AX_PAGE_SIZE
#define PGM (PG - 1ull)

static int nx_logged;

static void nx_note(void)
{
	if (!ax_mm_cpu_nx() && !__atomic_exchange_n(&nx_logged, 1, __ATOMIC_RELAXED)) {
		ax_log(AX_LOG_WARN, "uvm: CPU has no NX: W^X is NOT enforced on this CPU, user data pages are executable");
	}
}

static int brk_valid(const struct ax_uvm_state *s)
{
	return s->brk_start != 0 && !(s->brk_start & PGM) && s->brk_start >= AX_USER_RANGE_MIN &&
	       s->brk_start < AX_USER_RANGE_MAX && s->brk_cur >= s->brk_start && s->brk_cur <= AX_USER_RANGE_MAX;
}

/* End of the page-rounded brk area; == brk_start when the break is at the start or brk is invalid. */
static uint64_t brk_hi(const struct ax_uvm_state *s)
{
	return brk_valid(s) ? (s->brk_cur + PGM) & ~PGM : 0;
}

void ax_uvm_init(struct ax_uvm_state *s, uint64_t brk_start)
{
	uint32_t i;
	s->mmap_cursor = AX_USER_RANGE_MAX - AX_UVM_MMAP_TOP_GAP;
	s->nregions = 0;
	s->pad = 0;
	for (i = 0; i < AX_UVM_MAX_REGIONS; i++) {
		s->regions[i].start = 0; s->regions[i].len = 0; s->regions[i].prot = 0; s->regions[i].pad = 0;
	}
	if ((brk_start & PGM) || brk_start < AX_USER_RANGE_MIN || brk_start >= AX_USER_RANGE_MAX) {
		s->brk_start = 0;   /* invalid: every brk() fails with the unchanged break */
		s->brk_cur = 0;
		return;
	}
	s->brk_start = brk_start;
	s->brk_cur = brk_start;
}

void ax_uvm_fork(struct ax_uvm_state *child, const struct ax_uvm_state *parent)
{
	uint32_t i;
	child->brk_start = parent->brk_start;
	child->brk_cur = parent->brk_cur;
	child->mmap_cursor = parent->mmap_cursor;
	child->nregions = parent->nregions;
	child->pad = 0;
	for (i = 0; i < AX_UVM_MAX_REGIONS; i++)
		child->regions[i] = parent->regions[i];
}

/* Lowest limit brk growth must stay below: the mmap cursor, or the lowest region that lies ABOVE the brk area
 * (a FIXED mmap below brk_start must not block brk forever). */
static uint64_t lowest_mapped(const struct ax_uvm_state *s)
{
	uint64_t lo = s->mmap_cursor, top = brk_hi(s);
	for (uint32_t i = 0; i < s->nregions; i++)
		if (s->regions[i].start >= top && s->regions[i].start < lo) {
			lo = s->regions[i].start;
			break;   /* sorted: the first one at or above the brk top is the lowest */
		}
	return lo;
}

uint64_t ax_uvm_brk(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t addr)
{
	uint64_t cur = s->brk_cur;
	if (addr == 0)
		return cur;
	if (!brk_valid(s) || addr < s->brk_start || addr > AX_USER_RANGE_MAX)
		return cur;
	uint64_t old_top = brk_hi(s), new_top = (addr + PGM) & ~PGM;
	if (new_top > old_top) {
		uint64_t lo = lowest_mapped(s);
		if (lo < AX_UVM_BRK_GAP || new_top > lo - AX_UVM_BRK_GAP)
			return cur;
		if (ax_map_alloc(as, old_top, new_top - old_top, AX_MAP_USER | AX_MAP_WRITE) != 0)
			return cur;
		nx_note();   /* first successful user mapping */
	} else if (new_top < old_top) {
		if (ax_unmap_user(as, new_top, old_top - new_top) != 0)
			return cur;   /* internal error; nothing is promised about partly unmapped pages */
	}
	s->brk_cur = addr;
	return addr;
}

/* ---- region helpers ---- */
static int overlaps(uint64_t a, uint64_t alen, uint64_t b, uint64_t blen)
{
	return a < b + blen && b < a + alen;   /* all values are inside the user range: no wrap */
}

struct scan { int regions, brk, loader, split; };

/* Classify [a,e) (page aligned, inside the user range). 0 ok, -1 if a hole is too large to verify. */
static int classify(const struct ax_uvm_state *s, struct ax_aspace *as, uint64_t a, uint64_t e, struct scan *sc)
{
	uint64_t p = a, budget = AX_UVM_HOLE_SCAN_MAX;
	uint64_t bs = s->brk_start, be = brk_hi(s);
	sc->regions = sc->brk = sc->loader = sc->split = 0;
	while (p < e) {
		uint32_t i;
		uint64_t next = e, end = 0;
		int covered = 0;
		if (be > bs && p >= bs && p < be) { covered = 1; sc->brk = 1; end = be; }
		for (i = 0; i < s->nregions && !covered; i++) {
			const struct ax_uvm_region *r = &s->regions[i];
			if (p >= r->start && p < r->start + r->len) {
				covered = 1; sc->regions = 1; end = r->start + r->len;
				if (r->start < a && end > e) sc->split = 1;
				break;
			}
		}
		if (covered) { p = end < e ? end : e; continue; }
		if (be > bs && bs > p && bs < next) next = bs;
		for (i = 0; i < s->nregions; i++)
			if (s->regions[i].start > p && s->regions[i].start < next)
				next = s->regions[i].start;
		if ((next - p) / PG > budget)
			return -1;
		budget -= (next - p) / PG;
		for (; p < next; p += PG) {
			uint64_t phys;
			if (ax_translate(as, p, &phys, 0) == 0)
				sc->loader = 1;
		}
	}
	/* a split can also come from a range that ends inside one region and starts inside the same one */
	return 0;
}

/* Unmap [a,e) from our regions and edit the array. Preconditions: classify() found no brk/loader and the
 * array has room (checked by the caller). Pieces outside our regions are holes. */
static int cut(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t a, uint64_t e)
{
	struct ax_uvm_region tmp[AX_UVM_MAX_REGIONS + 1];
	uint32_t i, n = 0;
	int bad = 0;
	for (i = 0; i < s->nregions; i++) {
		struct ax_uvm_region r = s->regions[i];
		uint64_t re = r.start + r.len;
		if (bad || !overlaps(a, e - a, r.start, r.len)) { tmp[n++] = r; continue; }
		uint64_t ua = a > r.start ? a : r.start, ue = e < re ? e : re;
		if (ax_unmap_user(as, ua, ue - ua) != 0) {
			/* Unmap failed (walker corruption, e.g. a huge leaf). Keep this region and the rest as they were so
			 * regions[] never claims pages are gone that may still be mapped; earlier cuts already happened. */
			bad = 1; tmp[n++] = r; continue;
		}
		if (r.start < a) {
			struct ax_uvm_region l = r; l.len = a - r.start; tmp[n++] = l;
		}
		if (re > e) {
			struct ax_uvm_region h = r; h.start = e; h.len = re - e; tmp[n++] = h;
		}
	}
	for (i = 0; i < n; i++)
		s->regions[i] = tmp[i];
	s->nregions = n;
	return bad ? -AX_EINVAL : 0;
}

static void insert(struct ax_uvm_state *s, uint64_t start, uint64_t len, uint32_t prot)
{
	uint32_t i = s->nregions;
	while (i > 0 && s->regions[i - 1].start > start) {
		s->regions[i] = s->regions[i - 1];
		i--;
	}
	s->regions[i].start = start; s->regions[i].len = len; s->regions[i].prot = prot; s->regions[i].pad = 0;
	s->nregions++;
}

int64_t ax_uvm_mmap(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t hint, uint64_t len,
                    uint64_t prot, uint64_t flags)
{
	(void)hint;   /* v1: a non-FIXED hint is ignored */
	/* order (L04 B5): flags, prot (64-bit, before narrowing), len 0, len bound, FIXED checks, placement */
	if ((flags & (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS)) != (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS) || (flags & AX_MAP_SHARED))
		return -AX_EINVAL;   /* SHARED|PRIVATE together: Linux rejects too */
	if (prot & ~(uint64_t)(AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC))
		return -AX_EINVAL;
	if ((prot & AX_PROT_WRITE) && (prot & AX_PROT_EXEC))
		return -AX_EINVAL;
	if (prot == AX_PROT_NONE)
		return -AX_EINVAL;
	if (len == 0)
		return -AX_EINVAL;
	if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)   /* before rounding: no wrap */
		return -AX_ENOMEM;
	uint64_t plen = (len + PGM) & ~PGM;
	uint32_t mf = AX_MAP_USER | ((prot & AX_PROT_WRITE) ? AX_MAP_WRITE : 0) | ((prot & AX_PROT_EXEC) ? AX_MAP_EXEC : 0);
	int fixed = (flags & (AX_MAP_FIXED | AX_MAP_FIXED_NOREPLACE)) != 0;
	int noreplace = (flags & AX_MAP_FIXED_NOREPLACE) != 0;
	uint64_t addr;

	if (fixed) {
		struct scan sc;
		addr = hint;
		if (addr & PGM)
			return -AX_EINVAL;
		if (addr < AX_USER_RANGE_MIN)
			return -AX_EPERM;
		if (!ax_user_range_valid(addr, plen))
			return -AX_ENOMEM;
		if (classify(s, as, addr, addr + plen, &sc) != 0)
			return -AX_ENOMEM;   /* too large to verify there is no loader mapping */
		if (sc.brk || sc.loader || (noreplace && sc.regions))
			return noreplace ? -AX_EEXIST : -AX_ENOMEM;
		if (sc.regions ? s->nregions + 2 > AX_UVM_MAX_REGIONS : s->nregions + 1 > AX_UVM_MAX_REGIONS)
			return -AX_ENOMEM;
		if (sc.regions && cut(s, as, addr, addr + plen) != 0)
			return -AX_EINVAL;
		if (ax_map_alloc(as, addr, plen, mf) != 0)
			return -AX_ENOMEM;   /* replaced pages stay unmapped (Linux does the same) */
		nx_note();
		insert(s, addr, plen, (uint32_t)prot);
		return (int64_t)addr;
	}

	if (s->nregions >= AX_UVM_MAX_REGIONS)
		return -AX_ENOMEM;
	uint64_t lo = brk_valid(s) ? brk_hi(s) + AX_UVM_BRK_GAP : AX_USER_RANGE_MIN;
	uint64_t top = s->mmap_cursor;
	for (int guard = 0; guard < 4 * AX_UVM_MAX_REGIONS; guard++) {
		uint32_t i;
		int moved = 0;
		if (top < plen || top - plen < lo)
			return -AX_ENOMEM;
		addr = top - plen;
		for (i = 0; i < s->nregions; i++)
			if (overlaps(addr, plen, s->regions[i].start, s->regions[i].len)) {
				top = s->regions[i].start; moved = 1; break;
			}
		if (moved)
			continue;
		int rc = ax_map_alloc(as, addr, plen, mf);
		if (rc == 0) {
			nx_note();
			insert(s, addr, plen, (uint32_t)prot);
			s->mmap_cursor = addr;
			return (int64_t)addr;
		}
		if (rc != -AX_EEXIST)   /* ENOMEM, ENODEV (NXE not on yet) or anything unexpected: give up, do not retry */
			return -AX_ENOMEM;
		top = addr;   /* occupied by a mapping we do not own (loader): skip below it */
	}
	return -AX_ENOMEM;
}

int64_t ax_uvm_munmap(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t addr, uint64_t len)
{
	struct scan sc;
	if ((addr & PGM) || len == 0)
		return -AX_EINVAL;
	if (len > AX_USER_RANGE_MAX - AX_USER_RANGE_MIN)
		return -AX_EINVAL;
	uint64_t plen = (len + PGM) & ~PGM;
	if (!ax_user_range_valid(addr, plen))
		return -AX_EINVAL;
	if (classify(s, as, addr, addr + plen, &sc) != 0)
		return -AX_EINVAL;
	if (sc.brk || sc.loader)
		return -AX_EINVAL;
	if (sc.split && s->nregions + 1 > AX_UVM_MAX_REGIONS)
		return -AX_ENOMEM;
	if (!sc.regions)
		return 0;
	return cut(s, as, addr, addr + plen);
}
