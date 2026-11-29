/* SPDX-License-Identifier: MIT */
/* Hostile host cases for kernel/mm/uvm.c (L04-W10, T048), separate from test_uvm.c. Same fake map backend (copied, so
 * test_uvm.c stays untouched) plus ax_unmap failure injection. HOST ONLY: nothing here ran in QEMU.
 * Case names are the mutant kill names (see mutants_hostile.sh). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <ax/uvm.h>
#include <ax/paging.h>
#include <ax/user_range.h>
#include <ax/abi_types.h>
#include <ax/syscall.h>
#include <ax/mm_cpu.h>

/* ---------- fakes ---------- */
struct ax_aspace { int id; };
bool ax_mm_cpu_nx_enabled = true;
static int log_calls;
void ax_log(int level, const char *fmt, ...) { (void)level; (void)fmt; log_calls++; }

#define HN 32768
static struct ent { struct ax_aspace *as; uint64_t vpn; int st; int foreign; uint32_t flags; int dirty; } ht[HN];
static int force_rc, unmap_fail_at;   /* unmap_fail_at: fail the Nth ax_unmap call (1-based) without unmapping */
static long frames, frame_cap, inject_at, alloc_counter;
static int unmap_calls, unmap_violations, foreign_unmapped, map_wx, map_calls;
static uint32_t last_flags __attribute__((unused));

static struct ent *find(struct ax_aspace *as, uint64_t vpn)
{
	uint64_t h = (vpn * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)as) % HN;
	for (int i = 0; i < HN; i++) {
		struct ent *e = &ht[(h + i) % HN];
		if (e->st == 1 && e->as == as && e->vpn == vpn) return e;
		if (e->st == 0) return 0;
	}
	return 0;
}
static void put(struct ax_aspace *as, uint64_t vpn, int foreign, uint32_t flags)
{
	uint64_t h = (vpn * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)as) % HN;
	for (int i = 0; i < HN; i++) {
		struct ent *e = &ht[(h + i) % HN];
		if (e->st != 1) { e->as = as; e->vpn = vpn; e->st = 1; e->foreign = foreign; e->flags = flags; e->dirty = 0; frames++; return; }
	}
	fprintf(stderr, "fake table full\n"); _exit(70);
}
static void del(struct ent *e) { e->st = 2; frames--; }

int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags)
{
	map_calls++;
	if (force_rc) return force_rc;
	if ((flags & AX_MAP_WRITE) && (flags & AX_MAP_EXEC)) { map_wx++; return -22; }
	if ((virt | len) & 0xFFF || len == 0 || virt < AX_USER_MIN || virt + len < virt || virt + len > AX_USER_MAX) return -22;
	if (len / 4096 > (uint64_t)frame_cap) return -12;
	uint64_t n = len / 4096, i;
	for (i = 0; i < n; i++) {
		int fail = 0, rc = 0;
		if (find(as, virt / 4096 + i)) { fail = 1; rc = -17; }
		else if (inject_at >= 0 && alloc_counter++ == inject_at) { fail = 1; rc = -12; }
		else if (frames >= frame_cap) { fail = 1; rc = -12; }
		if (fail) {
			for (uint64_t j = 0; j < i; j++) del(find(as, virt / 4096 + j));
			return rc;
		}
		put(as, virt / 4096 + i, 0, flags);
	}
	last_flags = flags;
	return 0;
}
int ax_unmap_user(struct ax_aspace *as, uint64_t virt, size_t len)
{
	unmap_calls++;
	if (unmap_fail_at && unmap_calls == unmap_fail_at) return -22;
	if ((virt & 0xFFF) || (len & 0xFFF) || len == 0 || virt < AX_USER_RANGE_MIN || virt + len < virt || virt + len > AX_USER_RANGE_MAX) {
		unmap_violations++; return -22;
	}
	for (uint64_t i = 0; i < len / 4096; i++) {
		struct ent *e = find(as, virt / 4096 + i);
		if (e) { if (e->foreign) foreign_unmapped++; del(e); }
	}
	return 0;
}
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	struct ent *e = find(as, virt / 4096);
	if (!e) return -2;
	if (phys) *phys = 0x1000;
	if (flags) *flags = e->flags;
	return 0;
}

/* loader-style mapping made outside uvm */
static void loader_map(struct ax_aspace *as, uint64_t virt, uint64_t pages)
{ for (uint64_t i = 0; i < pages; i++) put(as, virt / 4096 + i, 1, AX_MAP_USER); }
static long pages_in(struct ax_aspace *as)
{ long n = 0; for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == as) n++; return n; }
/* NOTE: `frames` counts LEAF frames only. The real kernel keeps empty page-table pages linked after a failed map or an
 * unmap (walk.h), so a QEMU pmm free-count comparison returns to baseline only after ax_aspace_destroy. */
/* ---------- harness ---------- */
static int fails_total, cur_fail;
#define CK(c) do { if (!(c)) { cur_fail++; printf("  check failed line %d: %s\n", __LINE__, #c); } } while (0)
static struct ax_aspace A = { 1 };
static struct ax_uvm_state S;
#define RW (AX_PROT_READ | AX_PROT_WRITE)
#define ANON (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS)
#define BRK0 0x400000ull

static void reset(void)
{
	memset(ht, 0, sizeof ht);
	force_rc = 0; unmap_fail_at = 0; frames = 0; frame_cap = 20000; inject_at = -1; alloc_counter = 0;
	unmap_calls = unmap_violations = foreign_unmapped = map_wx = map_calls = log_calls = 0;
	ax_mm_cpu_nx_enabled = true;
	ax_uvm_init(&S, BRK0);
}
static void inv(const struct ax_uvm_state *s, struct ax_aspace *as)
{
	CK(s->nregions <= AX_UVM_MAX_REGIONS);
	for (uint32_t i = 0; i < s->nregions; i++) {
		const struct ax_uvm_region *r = &s->regions[i];
		CK(!(r->start & 0xFFF) && r->len && !(r->len & 0xFFF));
		CK(r->start >= AX_USER_RANGE_MIN && r->start + r->len <= AX_USER_RANGE_MAX);
		if (i) CK(s->regions[i - 1].start + s->regions[i - 1].len <= r->start);
		if (r->len <= 256 * 4096) for (uint64_t p = 0; p < r->len; p += 4096) CK(find(as, (r->start + p) / 4096) != 0);
	}
	CK(unmap_violations == 0); CK(foreign_unmapped == 0); CK(map_wx == 0);
}
static int64_t mm(uint64_t len, uint64_t prot, uint64_t flags, uint64_t hint)
{ return ax_uvm_mmap(&S, &A, hint, len, prot, flags); }
static int have_region(uint64_t start, uint64_t len)
{ for (uint32_t i = 0; i < S.nregions; i++) if (S.regions[i].start == start && S.regions[i].len == len) return 1; return 0; }

typedef void (*tfn)(void);
static void run(const char *name, tfn f)
{
	cur_fail = 0; reset(); f(); inv(&S, &A);
	if (cur_fail) { printf("FAIL %s\n", name); fails_total++; } else printf("PASS %s\n", name);
}
#define T(n) static void n(void)
#define R(n) run(#n, n)

/* ---------- helpers ---------- */
#define PGSZ 4096ull
#define KEEP(name) struct ax_uvm_state name; memcpy(&name, &S, sizeof S); long name##_frames = frames; long name##_pages = pages_in(&A)
#define SAME(name) (memcmp(&name, &S, sizeof S) == 0 && frames == name##_frames && pages_in(&A) == name##_pages)
#define RW_FIXED (ANON | AX_MAP_FIXED)

/* Every mapped page of A that is not foreign must lie inside a region or the brk area. */
static int all_pages_tracked(void)
{
	uint64_t bs = S.brk_start, be = S.brk_start ? (S.brk_cur + 0xFFF) & ~0xFFFull : 0;
	for (int i = 0; i < HN; i++) {
		if (ht[i].st != 1 || ht[i].as != &A || ht[i].foreign) continue;
		uint64_t a = ht[i].vpn * PGSZ; int ok = (a >= bs && a < be);
		for (uint32_t r = 0; r < S.nregions && !ok; r++)
			if (a >= S.regions[r].start && a < S.regions[r].start + S.regions[r].len) ok = 1;
		if (!ok) return 0;
	}
	return 1;
}

/* ---------- case 1: len = 2^64-4095 and neighbours ---------- */
T(h1_len_near_2p64)
{
	static const uint64_t L[] = { 0ull - 4095, 0ull - 1, 0ull - 4096, 1ull << 63, AX_USER_RANGE_MAX - AX_USER_RANGE_MIN + 1,
	                              AX_USER_RANGE_MAX - AX_USER_RANGE_MIN, 0xFFFFFFFFFFFFF000ull + 1 };
	KEEP(k);
	for (unsigned i = 0; i < sizeof L / sizeof *L; i++) {
		CK(mm(L[i], RW, ANON, 0) == -AX_ENOMEM);
		CK(mm(L[i], RW, RW_FIXED, 0x400000) == -AX_ENOMEM);
		CK(mm(L[i], RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x400000) == -AX_ENOMEM);
		CK(ax_uvm_munmap(&S, &A, 0x400000, L[i]) == -AX_EINVAL);
	}
	CK(SAME(k));
	CK(map_calls == 0 && unmap_calls == 0);   /* rejected before any map-layer call */
}
T(h1_len_rounds_to_zero)   /* 2^64-4095 rounds to 0 if added before the bound check */
{
	KEEP(k);
	CK(mm(0ull - 4095, RW, ANON, 0) < 0);
	CK(SAME(k) && map_calls == 0);
	CK(ax_uvm_munmap(&S, &A, 0x10000, 0ull - 4095) < 0);
	CK(SAME(k) && unmap_calls == 0);
}

/* ---------- case 2: addr + len wraps ---------- */
T(h2_addr_len_wrap)
{
	static const struct { uint64_t a, l; } W[] = {
		{ 0xFFFFFFFFFFFFF000ull, 0x2000 }, { 0xFFFFFFFFFFFFF000ull, 0x1000 }, { AX_USER_RANGE_MAX - 0x1000, 0x2000 },
		{ AX_USER_RANGE_MAX, 0x1000 }, { 0x8000000000000000ull, 0x8000000000000000ull }, { 0x7FFFFFFFFFFFE000ull, 0x4000 },
		{ 0xFFFF800000000000ull, 0x1000 }, { 0x400000, 0ull - 0x400000 } };
	KEEP(k);
	for (unsigned i = 0; i < sizeof W / sizeof *W; i++) {
		int64_t r = mm(W[i].l, RW, RW_FIXED, W[i].a);
		CK(r < 0);
		r = mm(W[i].l, RW, ANON | AX_MAP_FIXED_NOREPLACE, W[i].a);
		CK(r < 0);
		CK(ax_uvm_munmap(&S, &A, W[i].a, W[i].l) < 0);
	}
	CK(SAME(k));
	CK(map_calls == 0 && unmap_calls == 0);
}
T(h2_fixed_error_codes_at_edges)
{
	CK(mm(0x1000, RW, RW_FIXED, AX_USER_RANGE_MAX - 0x1000) == (int64_t)(AX_USER_RANGE_MAX - 0x1000));   /* last page ok */
	CK(mm(0x2000, RW, RW_FIXED, AX_USER_RANGE_MAX - 0x1000) == -AX_ENOMEM);
	CK(mm(0x1000, RW, RW_FIXED, AX_USER_RANGE_MAX) == -AX_ENOMEM);
	CK(mm(0x1000, RW, RW_FIXED, AX_USER_RANGE_MIN - 0x1000) == -AX_EPERM);
	CK(mm(0x1000, RW, RW_FIXED, AX_USER_RANGE_MIN + 1) == -AX_EINVAL);
}

/* ---------- case 3: region cap ---------- */
static uint64_t slot(unsigned i) { return 0x10000000ull + (uint64_t)i * 0x10000ull; }   /* one page every 64 KiB: never adjacent */
static void fill_cap(void)
{
	for (unsigned i = 0; i < AX_UVM_MAX_REGIONS; i++) CK(mm(PGSZ, RW, RW_FIXED, slot(i)) == (int64_t)slot(i));
	CK(S.nregions == AX_UVM_MAX_REGIONS);
}
T(h3_region_cap_65th)
{
	fill_cap();
	KEEP(k);
	CK(mm(PGSZ, RW, ANON, 0) == -AX_ENOMEM);                       /* non-FIXED */
	CK(mm(PGSZ, RW, RW_FIXED, slot(AX_UVM_MAX_REGIONS)) == -AX_ENOMEM);   /* FIXED into free space */
	CK(mm(PGSZ, RW, ANON | AX_MAP_FIXED_NOREPLACE, slot(AX_UVM_MAX_REGIONS)) == -AX_ENOMEM);
	CK(SAME(k));
	for (unsigned i = 0; i < AX_UVM_MAX_REGIONS; i++) CK(have_region(slot(i), PGSZ));
	CK(ax_uvm_munmap(&S, &A, slot(7), PGSZ) == 0);
	CK(S.nregions == AX_UVM_MAX_REGIONS - 1);
	CK(mm(PGSZ, RW, ANON, 0) > 0);                                  /* the freed slot is usable again */
	CK(S.nregions == AX_UVM_MAX_REGIONS);
}
T(h3_cap_replace_needs_two_slots)
{
	/* one big region + 62 small ones = 63: a FIXED replace in the middle of the big one leaves 3 pieces (+2 = 65) and must be
	 * refused whole; with +1 only the array would overflow by one slot */
	CK(mm(8 * PGSZ, RW, RW_FIXED, 0x20000000ull) == 0x20000000ll);
	for (unsigned i = 0; i < AX_UVM_MAX_REGIONS - 2; i++) CK(mm(PGSZ, RW, RW_FIXED, slot(i)) == (int64_t)slot(i));
	CK(S.nregions == AX_UVM_MAX_REGIONS - 1);
	KEEP(k);
	CK(mm(PGSZ, RW, RW_FIXED, 0x20000000ull + 3 * PGSZ) == -AX_ENOMEM);
	CK(SAME(k));
	CK(have_region(0x20000000ull, 8 * PGSZ));
}

/* ---------- case 4: munmap straddling uvm region and loader mapping ---------- */
T(h4_munmap_straddles_loader)
{
	int64_t a = mm(4 * PGSZ, RW, ANON, 0);
	CK(a > 0);
	loader_map(&A, (uint64_t)a - 3 * PGSZ, 3);                      /* loader pages directly below the region */
	loader_map(&A, (uint64_t)a + 4 * PGSZ, 2);                      /* ... and directly above */
	KEEP(k);
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a - PGSZ, 2 * PGSZ) == -AX_EINVAL);   /* loader + first uvm page */
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a + 3 * PGSZ, 2 * PGSZ) == -AX_EINVAL);   /* last uvm page + loader */
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a - 3 * PGSZ, 9 * PGSZ) == -AX_EINVAL);   /* everything */
	CK(SAME(k));
	CK(foreign_unmapped == 0);
	CK(have_region((uint64_t)a, 4 * PGSZ));
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a, 4 * PGSZ) == 0);          /* the clean range still works */
	CK(foreign_unmapped == 0 && pages_in(&A) == 5);
}
T(h4_munmap_loader_in_hole_between_regions)
{
	CK(mm(PGSZ, RW, RW_FIXED, slot(0)) > 0);
	CK(mm(PGSZ, RW, RW_FIXED, slot(2)) > 0);
	loader_map(&A, slot(1), 1);
	KEEP(k);
	CK(ax_uvm_munmap(&S, &A, slot(0), 3 * 0x10000ull) == -AX_EINVAL);
	CK(SAME(k) && foreign_unmapped == 0);
}

/* ---------- case 5: brk shrink past brk_start, brk vs mmap ---------- */
T(h5_brk_shrink_past_start)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 10 * PGSZ) == BRK0 + 10 * PGSZ);
	KEEP(k);
	static const uint64_t BAD[] = { BRK0 - 1, BRK0 - PGSZ, BRK0 - 2 * PGSZ, 0x1000, 1, AX_USER_RANGE_MIN, 0xFFFFFFFFFFFFFFFFull,
	                                AX_USER_RANGE_MAX + 1, 0x8000000000000000ull };
	for (unsigned i = 0; i < sizeof BAD / sizeof *BAD; i++) CK(ax_uvm_brk(&S, &A, BAD[i]) == BRK0 + 10 * PGSZ);
	CK(SAME(k));
	CK(unmap_calls == 0);
	CK(pages_in(&A) == 10);
	CK(ax_uvm_brk(&S, &A, BRK0) == BRK0);                           /* exactly brk_start is fine and frees everything */
	CK(pages_in(&A) == 0);
}
T(h5_brk_collides_with_mmap_region)
{
	CK(mm(PGSZ, RW, RW_FIXED, 0x800000) == 0x800000);
	uint64_t lim = 0x800000 - AX_UVM_BRK_GAP;
	CK(ax_uvm_brk(&S, &A, lim) == lim);
	KEEP(k);
	CK(ax_uvm_brk(&S, &A, lim + 1) == lim);                          /* would cross the gap */
	CK(ax_uvm_brk(&S, &A, 0x800000) == lim);
	CK(ax_uvm_brk(&S, &A, 0x900000) == lim);
	CK(SAME(k));
}

/* ---------- case 6: hint inside the brk range ---------- */
T(h6_hint_inside_brk)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 16 * PGSZ) == BRK0 + 16 * PGSZ);
	KEEP(k);
	int64_t a = mm(2 * PGSZ, RW, ANON, BRK0 + 2 * PGSZ);            /* advisory: must not land on the heap */
	CK(a > 0);
	CK((uint64_t)a + 2 * PGSZ <= BRK0 || (uint64_t)a >= BRK0 + 16 * PGSZ);
	CK(pages_in(&A) == k_pages + 2);
	CK(S.brk_cur == k.brk_cur);
	(void)k_frames;
	CK(mm(PGSZ, RW, RW_FIXED, BRK0 + 2 * PGSZ) == -AX_ENOMEM);      /* FIXED over the heap is refused, heap intact */
	CK(mm(PGSZ, RW, ANON | AX_MAP_FIXED_NOREPLACE, BRK0 + 2 * PGSZ) == -AX_EEXIST);
	CK(mm(4 * PGSZ, RW, RW_FIXED, BRK0 + 14 * PGSZ) == -AX_ENOMEM); /* straddling the top of the heap */
	CK(pages_in(&A) == k_pages + 2);
	CK(ax_uvm_brk(&S, &A, 0) == BRK0 + 16 * PGSZ);
}

/* ---------- findings (L04-W10 review of uvm.c 83e79cfc) ---------- */
T(h7_failed_unmap_keeps_regions_consistent)
{
	int64_t a = mm(3 * PGSZ, RW, ANON, 0);
	CK(a > 0);
	unmap_fail_at = 1;                                                /* the map layer refuses to unmap */
	int64_t r = ax_uvm_munmap(&S, &A, (uint64_t)a, 3 * PGSZ);
	CK(r < 0);
	CK(all_pages_tracked());                                          /* no mapped page may be forgotten by uvm */
}
T(h7_failed_unmap_in_cut_split)
{
	int64_t a = mm(6 * PGSZ, RW, ANON, 0);
	unmap_fail_at = 1;
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a + 2 * PGSZ, 2 * PGSZ) < 0);
	CK(all_pages_tracked());
	CK(pages_in(&A) == 6);
}
T(h7_failed_unmap_fixed_replace)
{
	int64_t a = mm(4 * PGSZ, RW, ANON, 0);
	unmap_fail_at = 1;
	CK(mm(PGSZ, RW, RW_FIXED, (uint64_t)a + PGSZ) < 0);
	CK(all_pages_tracked());
}
T(h7_failed_unmap_brk_shrink)
{
	ax_uvm_brk(&S, &A, BRK0 + 6 * PGSZ);
	unmap_fail_at = 1;
	CK(ax_uvm_brk(&S, &A, BRK0 + 2 * PGSZ) == BRK0 + 6 * PGSZ);
	CK(all_pages_tracked());
}
T(h8_shared_private_rejected)
{
	KEEP(k);
	CK(mm(PGSZ, RW, AX_MAP_SHARED | AX_MAP_PRIVATE | AX_MAP_ANONYMOUS, 0) == -AX_EINVAL);
	CK(mm(PGSZ, RW, AX_MAP_SHARED | AX_MAP_ANONYMOUS, 0) == -AX_EINVAL);
	CK(mm(PGSZ, RW, AX_MAP_SHARED | AX_MAP_PRIVATE | AX_MAP_ANONYMOUS | AX_MAP_FIXED, 0x400000) == -AX_EINVAL);
	CK(SAME(k) && map_calls == 0);
}
T(h9_hole_scan_boundary)
{
	uint64_t hi = AX_UVM_HOLE_SCAN_MAX;                               /* pages */
	CK(ax_uvm_munmap(&S, &A, 0x20000000ull, hi * PGSZ) == 0);          /* exactly the budget: verified, nothing there */
	CK(ax_uvm_munmap(&S, &A, 0x20000000ull, (hi + 1) * PGSZ) == -AX_EINVAL);   /* one page over: refused, documented */
	CK(mm((hi + 1) * PGSZ, RW, RW_FIXED, 0x20000000ull) == -AX_ENOMEM);
	CK(pages_in(&A) == 0 && S.nregions == 0);
}
T(h9_hole_scan_budget_is_per_call)
{
	CK(ax_uvm_munmap(&S, &A, 0x20000000ull, 40000 * PGSZ) == 0);
	CK(ax_uvm_munmap(&S, &A, 0x20000000ull, 40000 * PGSZ) == 0);     /* a second big hole is not charged to the first */
}

int main(void)
{
	R(h1_len_near_2p64); R(h1_len_rounds_to_zero); R(h2_addr_len_wrap); R(h2_fixed_error_codes_at_edges);
	R(h3_region_cap_65th); R(h3_cap_replace_needs_two_slots); R(h4_munmap_straddles_loader);
	R(h4_munmap_loader_in_hole_between_regions); R(h5_brk_shrink_past_start); R(h5_brk_collides_with_mmap_region);
	R(h6_hint_inside_brk);
	R(h7_failed_unmap_keeps_regions_consistent); R(h7_failed_unmap_in_cut_split); R(h7_failed_unmap_fixed_replace);
	R(h7_failed_unmap_brk_shrink); R(h8_shared_private_rejected); R(h9_hole_scan_boundary); R(h9_hole_scan_budget_is_per_call);
	printf("uvm hostile host tests: %d failed\n", fails_total);
	return fails_total ? 1 : 0;
}
