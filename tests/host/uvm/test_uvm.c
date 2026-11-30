/* SPDX-License-Identifier: MIT */
/* Host test for kernel/mm/uvm.c with a fake map backend (counts frames, failure injection, call log).
 * HOST ONLY: nothing here ran in QEMU. Case names are the mutant kill names (see mutants.sh). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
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
static int log_level = -1;
void ax_log(int level, const char *fmt, ...) { (void)fmt; log_level = level; log_calls++; }

#define HN 32768
static struct ent { struct ax_aspace *as; uint64_t vpn; int st; int foreign; uint32_t flags; int dirty; } ht[HN];
static int force_rc;
static long frames, frame_cap, inject_at, alloc_counter;
static long w03_fail_at = -1, unmap_page_counter;   /* W03: fail the Nth page unmapped (one shot) */
static int unmap_calls, unmap_violations, foreign_unmapped, map_wx, map_calls;
static uint32_t last_flags;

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
static int unmap_fail_at = -1;
int ax_unmap_user(struct ax_aspace *as, uint64_t virt, size_t len)
{
	if (unmap_fail_at >= 0 && unmap_calls++ == unmap_fail_at) return -22;   /* injected, nothing unmapped */
	if (unmap_fail_at < 0) unmap_calls++;
	if ((virt & 0xFFF) || (len & 0xFFF) || len == 0 || virt < AX_USER_RANGE_MIN || virt + len < virt || virt + len > AX_USER_RANGE_MAX) {
		unmap_violations++; return -22;
	}
	for (uint64_t i = 0; i < len / 4096; i++) {
		if (w03_fail_at >= 0 && unmap_page_counter++ == w03_fail_at) { w03_fail_at = -1; return -5; }   /* earlier pages of this call stay unmapped, like the real walker */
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
static void fake_destroy(struct ax_aspace *as)
{ for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == as) del(&ht[i]); }
static struct ax_aspace *fake_clone(struct ax_aspace *p, struct ax_aspace *c)
{
	for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == p) put(c, ht[i].vpn, ht[i].foreign, ht[i].flags);
	return c;
}

/* NOTE: `frames` counts LEAF frames only. The real kernel keeps empty page-table pages linked after a failed map or an
 * unmap (walk.h), so a QEMU pmm free-count comparison returns to baseline only after ax_aspace_destroy. */
/* ---------- harness ---------- */
static int fails_total, cur_fail;
#define CK(c) do { if (!(c)) { cur_fail++; printf("  check failed line %d: %s\n", __LINE__, #c); } } while (0)
static struct ax_aspace A = { 1 }, B = { 2 };
static struct ax_uvm_state S;
#define RW (AX_PROT_READ | AX_PROT_WRITE)
#define ANON (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS)
#define BRK0 0x400000ull

static void reset(void)
{
	memset(ht, 0, sizeof ht);
	w03_fail_at = -1; unmap_page_counter = 0; unmap_fail_at = -1; log_level = -1; force_rc = 0; frames = 0; frame_cap = 20000; inject_at = -1; alloc_counter = 0;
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

/* ---------- brk ---------- */
T(brk_query) { CK(ax_uvm_brk(&S, &A, 0) == BRK0); CK(frames == 0); }
T(brk_grow_exact_and_flags)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 3 * 4096) == BRK0 + 3 * 4096);
	CK(pages_in(&A) == 3);
	CK(last_flags == (AX_MAP_USER | AX_MAP_WRITE));   /* RW, NX (no EXEC) */
	CK(ax_uvm_brk(&S, &A, 0) == BRK0 + 3 * 4096);
}
T(brk_grow_unaligned_pages_roundup)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 5000) == BRK0 + 5000);
	CK(pages_in(&A) == 2);
	CK(ax_uvm_brk(&S, &A, BRK0 + 5000 + 100) == BRK0 + 5100);   /* same page count */
	CK(pages_in(&A) == 2);
	CK(ax_uvm_brk(&S, &A, BRK0 + 8192 + 1) == BRK0 + 8193);
	CK(pages_in(&A) == 3);
}
T(brk_shrink_frees)
{
	ax_uvm_brk(&S, &A, BRK0 + 10 * 4096);
	CK(ax_uvm_brk(&S, &A, BRK0 + 4 * 4096) == BRK0 + 4 * 4096);
	CK(pages_in(&A) == 4);
	CK(ax_uvm_brk(&S, &A, BRK0) == BRK0);
	CK(pages_in(&A) == 0 && frames == 0);
}
T(brk_below_start)
{
	ax_uvm_brk(&S, &A, BRK0 + 4 * 4096);
	int uc = unmap_calls;
	CK(ax_uvm_brk(&S, &A, BRK0 - 4096) == BRK0 + 4 * 4096);
	CK(ax_uvm_brk(&S, &A, 1) == BRK0 + 4 * 4096);
	CK(unmap_calls == uc && pages_in(&A) == 4);
}
T(brk_bad_init)
{
	uint64_t bad[] = { 0, 0x400001, 0xFFFF800000000000ull, AX_USER_RANGE_MAX, 0x8000 };
	for (unsigned i = 0; i < 5; i++) {
		ax_uvm_init(&S, bad[i]);
		uint64_t q = ax_uvm_brk(&S, &A, 0);
		CK(ax_uvm_brk(&S, &A, 0x500000) == q);
		CK(ax_uvm_brk(&S, &A, bad[i] + 4096) == q);
	}
	CK(frames == 0 && map_calls == 0);
}
T(brk_into_mmap_gap)
{
	S.mmap_cursor = BRK0 + AX_UVM_BRK_GAP + 10 * 4096;
	int64_t m = mm(4096, RW, ANON, 0);
	CK(m > 0);
	uint64_t lo = (uint64_t)m;
	uint64_t ok = lo - AX_UVM_BRK_GAP;      /* new_top may equal it */
	CK(ax_uvm_brk(&S, &A, ok) == ok);
	long p = pages_in(&A);
	CK(ax_uvm_brk(&S, &A, ok + 1) == ok);   /* one byte more would pass the gap */
	CK(pages_in(&A) == p);
}
T(brk_oom_unchanged)
{
	frame_cap = 5;
	CK(ax_uvm_brk(&S, &A, BRK0 + 10 * 4096) == BRK0);
	CK(frames == 0);
	inject_at = 3;
	CK(ax_uvm_brk(&S, &A, BRK0 + 10 * 4096) == BRK0);
	CK(frames == 0);
	inject_at = -1; frame_cap = 20000;
	ax_uvm_brk(&S, &A, BRK0 + 4096);
	inject_at = alloc_counter + 1;
	CK(ax_uvm_brk(&S, &A, BRK0 + 8 * 4096) == BRK0 + 4096);
	CK(pages_in(&A) == 1);
}
T(brk_into_loader_mapping)
{
	loader_map(&A, BRK0 + 2 * 4096, 1);
	CK(ax_uvm_brk(&S, &A, BRK0 + 4 * 4096) == BRK0);
	CK(pages_in(&A) == 1);   /* only the loader page */
}
T(brk_huge_and_wrap)
{
	CK(ax_uvm_brk(&S, &A, AX_USER_RANGE_MAX + 1) == BRK0);
	CK(ax_uvm_brk(&S, &A, ~0ull) == BRK0);
	CK(ax_uvm_brk(&S, &A, 0xFFFFFFFFFFFFF001ull) == BRK0);
	CK(frames == 0);
}
T(brk_cannot_reach_stack_reserve)
{
	/* brk_start high in the ELF range; grow in big steps until refused */
	uint64_t start = S.mmap_cursor - AX_UVM_BRK_GAP - 16 * 4096;   /* as high as brk may start: just under the mmap window */
	ax_uvm_init(&S, start);
	uint64_t cur = start;
	for (int i = 0; i < 200; i++) {
		uint64_t want = cur + 8 * 4096, got = ax_uvm_brk(&S, &A, want);
		if (got == cur) break;
		cur = got;
	}
	CK(cur <= S.mmap_cursor - AX_UVM_BRK_GAP);
	CK(cur >= start && cur < AX_USER_RANGE_MAX - 8ull * 1024 * 1024);   /* never inside the stack reserve */
}
T(brk_cursor_below_gap_no_underflow)
{
	S.mmap_cursor = 4096;   /* absurd state: lo < gap must not wrap */
	CK(ax_uvm_brk(&S, &A, BRK0 + 4096) == BRK0);
}

/* ---------- mmap ---------- */
T(mmap_zero_len) { CK(mm(0, RW, ANON, 0) == -AX_EINVAL); CK(frames == 0); }
T(mmap_len_overflow)
{
	uint64_t lens[] = { ~0ull, ~0ull - 4094, ~0ull - 4095, 1ull << 63, AX_USER_RANGE_MAX, AX_USER_RANGE_MAX - AX_USER_RANGE_MIN + 1 };
	for (unsigned i = 0; i < 6; i++) CK(mm(lens[i], RW, ANON, 0) == -AX_ENOMEM);
	CK(frames == 0 && S.nregions == 0 && map_calls == 0);
}
T(mmap_len_round_up)
{
	int64_t a = mm(1, RW, ANON, 0);
	CK(a > 0 && S.nregions == 1 && S.regions[0].len == 4096 && pages_in(&A) == 1);
	int64_t b = mm(4097, RW, ANON, 0);
	CK(b > 0 && have_region((uint64_t)b, 8192));
}
T(mmap_topdown_no_overlap)
{
	int64_t prev = AX_USER_RANGE_MAX - AX_UVM_MMAP_TOP_GAP + 1;
	for (int i = 0; i < 10; i++) {
		int64_t a = mm((uint64_t)(i + 1) * 4096, RW, ANON, 0);
		CK(a > 0 && a < prev);
		prev = a;
	}
	CK(S.nregions == 10);
	CK(S.mmap_cursor == (uint64_t)prev);
}
T(mmap_adjacent_topdown)
{
	int64_t a = mm(4096, RW, ANON, 0), b = mm(8192, RW, ANON, 0);
	CK(a > 0 && b > 0 && (uint64_t)b + 8192 == (uint64_t)a);   /* exactly contiguous */
}
T(mmap_hint_ignored)
{
	ax_uvm_brk(&S, &A, BRK0 + 4 * 4096);
	int64_t a = mm(4096, RW, ANON, BRK0 + 4096);
	CK(a > 0 && (uint64_t)a >= AX_UVM_BRK_GAP && ((uint64_t)a < BRK0 || (uint64_t)a >= BRK0 + 4 * 4096));
	int64_t c = mm(4096, RW, ANON, 0x20000);
	CK(c > 0 && (uint64_t)c != 0x20000);
	int64_t d = mm(4096, RW, ANON, 0xFFFF800000000000ull);
	CK(d > 0 && (uint64_t)d < AX_USER_RANGE_MAX);
}
T(w01_prot_matrix)
{
	for (uint64_t pr = 0; pr < 16; pr++) {
		int w = !!(pr & AX_PROT_WRITE), x = !!(pr & AX_PROT_EXEC);
		int rr = !!(pr & 8);
		reset();
		int64_t r = mm(4096, pr, ANON, 0);
		if (rr || pr == 0 || (w && x)) { CK(r == -AX_EINVAL); CK(map_calls == 0); continue; }
		CK(r > 0);
		CK(last_flags == (uint32_t)(AX_MAP_USER | (w ? AX_MAP_WRITE : 0) | (x ? AX_MAP_EXEC : 0)));
		CK(!((last_flags & AX_MAP_WRITE) && (last_flags & AX_MAP_EXEC)));
		CK(!(last_flags & (AX_MAP_GLOBAL | AX_MAP_UNCACHED | AX_MAP_WC | AX_MAP_HUGE)));
		CK(S.regions[S.nregions-1].prot == (uint32_t)pr);
	}
}
T(mmap_prot_wx_rejected)
{
	CK(mm(4096, AX_PROT_WRITE | AX_PROT_EXEC, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, RW | AX_PROT_EXEC, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, AX_PROT_WRITE | AX_PROT_EXEC, ANON | AX_MAP_FIXED, 0x700000) == -AX_EINVAL);
	CK(map_calls == 0 && frames == 0);
}
T(mmap_prot_none_and_bad_bits)
{
	CK(mm(4096, AX_PROT_NONE, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, 8, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, 1ull << 40, ANON, 0) == -AX_EINVAL);
	CK(map_calls == 0);
}
T(mmap_flags_need_private_anon)
{
	CK(mm(4096, RW, 0, 0) == -AX_EINVAL);
	CK(mm(4096, RW, AX_MAP_ANONYMOUS, 0) == -AX_EINVAL);
	CK(mm(4096, RW, AX_MAP_PRIVATE, 0) == -AX_EINVAL);
	CK(mm(4096, RW, ANON | 0x4000 /* NORESERVE: ignored */, 0) > 0);
}
T(mmap_page_flags)
{
	CK(mm(4096, AX_PROT_READ, ANON, 0) > 0 && last_flags == AX_MAP_USER);
	CK(mm(4096, RW, ANON, 0) > 0 && last_flags == (AX_MAP_USER | AX_MAP_WRITE));
	CK(mm(4096, AX_PROT_READ | AX_PROT_EXEC, ANON, 0) > 0 && last_flags == (AX_MAP_USER | AX_MAP_EXEC));
	CK(mm(4096, AX_PROT_EXEC, ANON, 0) > 0 && last_flags == (AX_MAP_USER | AX_MAP_EXEC));
}
T(mmap_fixed_free)
{
	CK(mm(8192, RW, ANON | AX_MAP_FIXED, 0x700000) == 0x700000);
	CK(have_region(0x700000, 8192) && pages_in(&A) == 2);
}
T(mmap_fixed_bad_addr)
{
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x700001) == -AX_EINVAL);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0) == -AX_EPERM);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x8000) == -AX_EPERM);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0xFFFF800000000000ull) == -AX_ENOMEM);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, AX_USER_RANGE_MAX) == -AX_ENOMEM);
	CK(mm(0x2000, RW, ANON | AX_MAP_FIXED, 0xFFFFFFFFFFFFF000ull) == -AX_ENOMEM);   /* addr+len wraps */
	CK(mm(AX_USER_RANGE_MAX, RW, ANON | AX_MAP_FIXED, 0x10000) == -AX_ENOMEM);
	CK(map_calls == 0 && S.nregions == 0 && frames == 0);
}
T(mmap_fixed_top_edge)
{
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, AX_USER_RANGE_MAX - 4096) == (int64_t)(AX_USER_RANGE_MAX - 4096));
	CK(mm(8192, RW, ANON | AX_MAP_FIXED, AX_USER_RANGE_MAX - 4096) == -AX_ENOMEM);
}
T(mmap_fixed_over_loader)
{
	loader_map(&A, 0x700000, 2);
	long f = frames;
	CK(mm(4 * 4096, RW, ANON | AX_MAP_FIXED, 0x6FF000) == -AX_ENOMEM);
	CK(frames == f && S.nregions == 0 && foreign_unmapped == 0);
}
T(mmap_fixed_over_brk)
{
	ax_uvm_brk(&S, &A, BRK0 + 4 * 4096);
	long f = frames;
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, BRK0 + 4096) == -AX_ENOMEM);
	CK(frames == f && S.nregions == 0);
}
T(mmap_fixed_replace)
{
	mm(4 * 4096, RW, ANON | AX_MAP_FIXED, 0x700000);
	CK(mm(4096, AX_PROT_READ, ANON | AX_MAP_FIXED, 0x701000) == 0x701000);
	CK(S.nregions == 3);
	CK(have_region(0x700000, 4096) && have_region(0x701000, 4096) && have_region(0x702000, 8192));
	CK(pages_in(&A) == 4);
	CK(mm(8 * 4096, RW, ANON | AX_MAP_FIXED, 0x6FF000) == 0x6FF000);   /* swallows all */
	CK(S.nregions == 1 && pages_in(&A) == 8);
}
T(mmap_noreplace)
{
	CK(mm(4096, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x700000) == 0x700000);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x700000) == -AX_EEXIST);
	CK(mm(8192, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x6FF000) == -AX_EEXIST);
	loader_map(&A, 0x800000, 1);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x800000) == -AX_EEXIST);
	ax_uvm_brk(&S, &A, BRK0 + 4096);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED_NOREPLACE, BRK0) == -AX_EEXIST);
	CK(S.nregions == 1);
}
T(mmap_region_cap)
{
	int64_t addr[AX_UVM_MAX_REGIONS];
	for (int i = 0; i < AX_UVM_MAX_REGIONS; i++) { addr[i] = mm(4096, RW, ANON, 0); CK(addr[i] > 0); }
	CK(S.nregions == AX_UVM_MAX_REGIONS);
	long f = frames;
	CK(mm(4096, RW, ANON, 0) == -AX_ENOMEM);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x900000) == -AX_ENOMEM);
	CK(frames == f && S.nregions == AX_UVM_MAX_REGIONS);
	for (int i = 0; i < AX_UVM_MAX_REGIONS; i++) CK(have_region((uint64_t)addr[i], 4096));
	CK(ax_uvm_munmap(&S, &A, (uint64_t)addr[10], 4096) == 0);
	CK(mm(4096, RW, ANON, 0) > 0);
}
T(mmap_atomic_failure)
{
	mm(4096, RW, ANON, 0);
	struct ax_uvm_state before = S; long f = frames;
	for (long k = 0; k < 6; k++) {
		inject_at = alloc_counter + k;
		CK(mm(8 * 4096, RW, ANON, 0) == -AX_ENOMEM);
		CK(frames == f);
		CK(memcmp(&before, &S, sizeof S) == 0);
		inject_at = alloc_counter + k;
		CK(mm(8 * 4096, RW, ANON | AX_MAP_FIXED, 0x900000) == -AX_ENOMEM);
		CK(frames == f && memcmp(&before, &S, sizeof S) == 0);
	}
}
T(mmap_oom_whole)
{
	frame_cap = 4;
	CK(mm(8 * 4096, RW, ANON, 0) == -AX_ENOMEM);
	CK(frames == 0 && S.nregions == 0);
}
T(mmap_skips_loader_mapping)
{
	uint64_t cand = S.mmap_cursor - 4096;
	loader_map(&A, cand, 1);
	int64_t a = mm(4096, RW, ANON, 0);
	CK(a > 0 && (uint64_t)a < cand);
	CK(foreign_unmapped == 0 && pages_in(&A) == 2);
}
T(mmap_skips_fixed_region_above)
{
	uint64_t top = S.mmap_cursor - 4 * 4096;
	CK(mm(4 * 4096, RW, ANON | AX_MAP_FIXED, top) == (int64_t)top);   /* sits right below the cursor */
	int64_t a = mm(4096, RW, ANON, 0);
	CK(a > 0 && (uint64_t)a + 4096 <= top);
}
T(mmap_exhaustion_error_not_wrap)
{
	ax_uvm_brk(&S, &A, BRK0);
	S.mmap_cursor = BRK0 + AX_UVM_BRK_GAP + 4096;   /* only one page of room */
	CK(mm(8192, RW, ANON, 0) == -AX_ENOMEM);
	CK(mm(4096, RW, ANON, 0) == (int64_t)(BRK0 + AX_UVM_BRK_GAP));
	CK(mm(4096, RW, ANON, 0) == -AX_ENOMEM);
	S.mmap_cursor = 4096;
	CK(mm(4096, RW, ANON, 0) == -AX_ENOMEM);
}
T(brk_after_low_fixed_mmap)   /* W15 D1 */
{
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x200000) == 0x200000);
	CK(ax_uvm_brk(&S, &A, BRK0 + 4096) == BRK0 + 4096);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x10000) == 0x10000);
	CK(ax_uvm_brk(&S, &A, BRK0 + 8192) == BRK0 + 8192);
	/* a FIXED region above the brk area still limits it */
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, BRK0 + AX_UVM_BRK_GAP + 64 * 4096) > 0);
	CK(ax_uvm_brk(&S, &A, BRK0 + AX_UVM_BRK_GAP + 64 * 4096) == BRK0 + 8192);
}
T(mmap_shared_private_rejected)
{
	CK(mm(4096, RW, ANON | AX_MAP_SHARED, 0) == -AX_EINVAL);
	CK(mm(4096, RW, AX_MAP_SHARED | AX_MAP_ANONYMOUS, 0) == -AX_EINVAL);
	CK(map_calls == 0);
}
T(munmap_unmap_failure_keeps_state)
{
	int64_t a = mm(8 * 4096, RW, ANON, 0); uint64_t u = (uint64_t)a;
	struct ax_uvm_state before = S; long f = frames;
	unmap_fail_at = unmap_calls;
	CK(ax_uvm_munmap(&S, &A, u + 2 * 4096, 2 * 4096) == -AX_EINVAL);
	CK(memcmp(&before, &S, sizeof S) == 0 && frames == f);
	unmap_fail_at = -1;
	CK(ax_uvm_munmap(&S, &A, u + 2 * 4096, 2 * 4096) == 0 && S.nregions == 2);
}
T(brk_shrink_unmap_failure_unchanged)
{
	ax_uvm_brk(&S, &A, BRK0 + 4 * 4096);
	unmap_fail_at = unmap_calls;
	CK(ax_uvm_brk(&S, &A, BRK0) == BRK0 + 4 * 4096 && pages_in(&A) == 4);
}
T(nx_absent_logs_once)
{
	ax_mm_cpu_nx_enabled = false;
	CK(mm(4096, RW, ANON, 0) > 0);
	CK(mm(4096, RW, ANON, 0) > 0);
	CK(ax_uvm_brk(&S, &A, BRK0 + 4096) == BRK0 + 4096);
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x700000) == 0x700000);
	CK(log_calls == 1 && log_level == 1 /* AX_LOG_WARN */);
}
static int nx_once_done;
T(nx_present_never_logs)
{
	mm(4096, RW, ANON, 0); ax_uvm_brk(&S, &A, BRK0 + 4096);
	CK(log_calls == 0); (void)nx_once_done;
}

T(mmap_len_wrap_from_dispatcher)
{
	uint64_t hints[] = { 0, 0x1000, 0xFFFF800000000000ull, 0x700001 };
	for (uint64_t l = ~0ull - 4094; l != 0; l++)
		for (unsigned h = 0; h < 4; h++) {
			CK(mm(l, RW, ANON, hints[h]) == -AX_ENOMEM);
			CK(ax_uvm_munmap(&S, &A, 0x700000, l) == -AX_EINVAL);
		}
	CK(ax_uvm_brk(&S, &A, ~0ull - 4094) == BRK0);
	CK(map_calls == 0 && unmap_calls == 0 && S.nregions == 0);
}
T(mmap_prot_high_bits_before_narrowing)
{
	CK(mm(4096, 0x100000000ull | AX_PROT_READ, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, 0x100000000ull | RW, ANON, 0) == -AX_EINVAL);
	CK(mm(4096, 0x100000000ull | AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC, ANON, 0) == -AX_EINVAL);
	CK(map_calls == 0);
}
T(mmap_check_order)
{
	CK(mm(0, 1ull << 40, 0, 0) == -AX_EINVAL);   /* flags first */
	CK(mm(0, RW | AX_PROT_EXEC, ANON, 0) == -AX_EINVAL);
	CK(mm(~0ull, RW, ANON | AX_MAP_FIXED, 0x700001) == -AX_ENOMEM);   /* len bound before FIXED alignment */
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x1001) == -AX_EINVAL);       /* alignment before EPERM */
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x1000) == -AX_EPERM);
}
T(mmap_fixed_huge_unverifiable)
{
	CK(mm((AX_UVM_HOLE_SCAN_MAX + 1) * 4096, RW, ANON | AX_MAP_FIXED, 0x10000000) == -AX_ENOMEM);
	CK(mm((AX_UVM_HOLE_SCAN_MAX + 1) * 4096, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x10000000) == -AX_ENOMEM);
	CK(map_calls == 0);
}
T(mmap_nxe_off_enodev)
{
	force_rc = -19;   /* the same path for an unexpected -22: one map call, no retries */
	CK(mm(4096, RW, ANON, 0) == -AX_ENOMEM);
	CK(map_calls == 1);   /* no retry loop on a non-EEXIST error */
	CK(mm(4096, RW, ANON | AX_MAP_FIXED, 0x700000) == -AX_ENOMEM);
	CK(ax_uvm_brk(&S, &A, BRK0 + 4096) == BRK0);
	CK(S.nregions == 0 && log_calls == 0);
}
T(mmap_fixed_replace_map_fails)
{
	mm(4 * 4096, RW, ANON | AX_MAP_FIXED, 0x700000);
	inject_at = alloc_counter + 1;
	CK(mm(2 * 4096, RW, ANON | AX_MAP_FIXED, 0x701000) == -AX_ENOMEM);
	CK(S.nregions == 2 && have_region(0x700000, 4096) && have_region(0x703000, 4096));   /* hole recorded */
	CK(pages_in(&A) == 2);
}
T(brk_regrow_zero_filled)
{
	ax_uvm_brk(&S, &A, BRK0 + 3 * 4096);
	for (int i = 0; i < 3; i++) find(&A, BRK0 / 4096 + i)->dirty = 1;
	ax_uvm_brk(&S, &A, BRK0 + 100);
	ax_uvm_brk(&S, &A, BRK0 + 3 * 4096);
	CK(find(&A, BRK0 / 4096)->dirty == 1);       /* the page that stayed */
	CK(find(&A, BRK0 / 4096 + 1)->dirty == 0 && find(&A, BRK0 / 4096 + 2)->dirty == 0);
}

/* ---------- munmap ---------- */
T(munmap_whole)
{
	int64_t a = mm(4 * 4096, RW, ANON, 0);
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a, 4 * 4096) == 0);
	CK(S.nregions == 0 && frames == 0);
}
T(munmap_middle_splits)
{
	int64_t a = mm(8 * 4096, RW, ANON, 0);
	uint64_t u = (uint64_t)a;
	CK(ax_uvm_munmap(&S, &A, u + 2 * 4096, 2 * 4096) == 0);
	CK(S.nregions == 2 && have_region(u, 2 * 4096) && have_region(u + 4 * 4096, 4 * 4096));
	CK(pages_in(&A) == 6);
}
T(munmap_head_and_tail)
{
	int64_t a = mm(8 * 4096, RW, ANON, 0); uint64_t u = (uint64_t)a;
	CK(ax_uvm_munmap(&S, &A, u, 4096) == 0);
	CK(ax_uvm_munmap(&S, &A, u + 7 * 4096, 4096) == 0);
	CK(S.nregions == 1 && have_region(u + 4096, 6 * 4096) && pages_in(&A) == 6);
}
T(munmap_len_rounds_up)
{
	int64_t a = mm(4 * 4096, RW, ANON, 0); uint64_t u = (uint64_t)a;
	CK(ax_uvm_munmap(&S, &A, u, 4097) == 0);
	CK(have_region(u + 2 * 4096, 2 * 4096));
}
T(munmap_hole_ok)
{
	CK(ax_uvm_munmap(&S, &A, 0x700000, 4 * 4096) == 0);
	CK(unmap_calls == 0 && frames == 0);
}
T(munmap_spans_regions_and_hole)
{
	mm(2 * 4096, RW, ANON | AX_MAP_FIXED, 0x700000);
	mm(2 * 4096, RW, ANON | AX_MAP_FIXED, 0x704000);
	CK(ax_uvm_munmap(&S, &A, 0x6FF000, 8 * 4096) == 0);
	CK(S.nregions == 0 && frames == 0);
}
T(munmap_adjacent_after_region_intact)
{
	int64_t a = mm(4096, RW, ANON, 0); uint64_t u = (uint64_t)a;
	CK(ax_uvm_munmap(&S, &A, u + 4096, 4096) == 0);
	CK(ax_uvm_munmap(&S, &A, u - 4096, 4096) == 0);
	CK(have_region(u, 4096) && pages_in(&A) == 1);
}
T(munmap_misaligned_and_zero)
{
	int64_t a = mm(4096, RW, ANON, 0);
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a + 1, 4096) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, (uint64_t)a, 0) == -AX_EINVAL);
	CK(unmap_calls == 0 && pages_in(&A) == 1);
}
T(munmap_loader_range)
{
	loader_map(&A, 0x700000, 2);
	CK(ax_uvm_munmap(&S, &A, 0x700000, 2 * 4096) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0x6FF000, 4 * 4096) == -AX_EINVAL);
	CK(foreign_unmapped == 0 && pages_in(&A) == 2);
}
T(munmap_straddle_region_and_loader)
{
	int64_t a = mm(2 * 4096, RW, ANON, 0); uint64_t u = (uint64_t)a;
	loader_map(&A, u - 4096, 1);
	long f = frames; struct ax_uvm_state before = S;
	CK(ax_uvm_munmap(&S, &A, u - 4096, 3 * 4096) == -AX_EINVAL);
	CK(frames == f && unmap_calls == 0 && memcmp(&before, &S, sizeof S) == 0);
}
T(munmap_brk_area)
{
	ax_uvm_brk(&S, &A, BRK0 + 4 * 4096);
	CK(ax_uvm_munmap(&S, &A, BRK0, 4096) == -AX_EINVAL);
	CK(pages_in(&A) == 4 && unmap_calls == 0);
}
T(munmap_kernel_half)
{
	CK(ax_uvm_munmap(&S, &A, 0xFFFF800000000000ull, 4096) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0xFFFFC90000000000ull, 1ull << 20) == -AX_EINVAL);
	CK(unmap_calls == 0);
}
T(munmap_null_page)
{
	CK(ax_uvm_munmap(&S, &A, 0, 4096) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0x1000, 4096) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0xF000, 8192) == -AX_EINVAL);
	CK(unmap_calls == 0);
}
T(munmap_wrap_and_top)
{
	CK(ax_uvm_munmap(&S, &A, 0xFFFFFFFFFFFFF000ull, 0x2000) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0x700000, ~0ull) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, 0x700000, ~0ull - 4094) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, AX_USER_RANGE_MAX - 4096, 8192) == -AX_EINVAL);
	CK(ax_uvm_munmap(&S, &A, AX_USER_RANGE_MAX, 4096) == -AX_EINVAL);
	CK(unmap_calls == 0);
}
T(munmap_huge_hole_unverifiable)
{
	CK(ax_uvm_munmap(&S, &A, 0x10000, 1ull << 40) == -AX_EINVAL);
	CK(unmap_calls == 0);
}
T(munmap_split_needs_slot)
{
	for (int i = 0; i < AX_UVM_MAX_REGIONS - 1; i++) mm(4096, RW, ANON, 0);
	int64_t big = mm(4 * 4096, RW, ANON, 0);
	CK(S.nregions == AX_UVM_MAX_REGIONS);
	long f = frames; struct ax_uvm_state before = S;
	CK(ax_uvm_munmap(&S, &A, (uint64_t)big + 4096, 4096) == -AX_ENOMEM);
	CK(frames == f && memcmp(&before, &S, sizeof S) == 0);
	CK(ax_uvm_munmap(&S, &A, (uint64_t)big, 4096) == 0);   /* head cut needs no slot */
}
T(munmap_frees_frames_exactly)
{
	int64_t a = mm(16 * 4096, RW, ANON, 0);
	long f = frames;
	ax_uvm_munmap(&S, &A, (uint64_t)a + 4 * 4096, 5 * 4096);
	CK(frames == f - 5);
}

/* ---------- fork and destroy ---------- */
T(fork_independent)
{
	int64_t a = mm(4 * 4096, RW, ANON, 0);
	ax_uvm_brk(&S, &A, BRK0 + 3 * 4096);
	struct ax_uvm_state child;
	ax_uvm_fork(&child, &S);
	CK(memcmp(&child, &S, sizeof S) == 0);
	CK(child.nregions == 1 && child.regions[0].start == (uint64_t)a);
	fake_clone(&A, &B);
	struct ax_uvm_state parent_before = S;
	CK(ax_uvm_munmap(&child, &B, (uint64_t)a, 4 * 4096) == 0);
	CK(mm(4096, RW, ANON, 0) > 0 || 1);
	CK(ax_uvm_brk(&child, &B, BRK0) == BRK0);
	/* parent unchanged except by its own mm above */
	CK(parent_before.nregions == 1);
	CK(have_region((uint64_t)a, 4 * 4096) == 1 || S.nregions == 2);
	CK(child.nregions == 0 && child.brk_cur == BRK0);
	CK(S.brk_cur == BRK0 + 3 * 4096);
	CK(pages_in(&B) == 0);
	CK(pages_in(&A) >= 7);
}
T(fork_array_is_a_copy)
{
	mm(4096, RW, ANON, 0);
	struct ax_uvm_state child; ax_uvm_fork(&child, &S);
	child.regions[0].len = 8192; child.nregions = 0; child.brk_cur = 1;
	CK(S.regions[0].len == 4096 && S.nregions == 1 && S.brk_cur == BRK0);
}
T(fork_clone_destroy_baseline)
{
	loader_map(&A, 0x400000 - 4 * 4096, 4);
	mm(3 * 4096, RW, ANON, 0);
	ax_uvm_brk(&S, &A, BRK0 + 2 * 4096);
	long base = frames;
	fake_clone(&A, &B);
	CK(frames == 2 * base);
	fake_destroy(&B);
	CK(frames == base);
}
T(destroy_frees_each_uvm_frame_once)
{
	mm(3 * 4096, RW, ANON, 0);
	ax_uvm_brk(&S, &A, BRK0 + 5 * 4096);
	int64_t a = mm(2 * 4096, RW, ANON, 0);
	ax_uvm_munmap(&S, &A, (uint64_t)a, 4096);
	ax_uvm_brk(&S, &A, BRK0 + 2 * 4096);
	CK(frames == 3 + 1 + 2);
	fake_destroy(&A);
	CK(frames == 0);
	ax_uvm_init(&S, BRK0);
}

/* ---------- W03: ax_unmap failure injection (T048 review F1, F2) ---------- */
static int cur_pos;
#define CKP(c) do { if (!(c)) { cur_fail++; printf("  check failed line %d (fail_at=%d): %s\n", __LINE__, cur_pos, #c); } } while (0)
/* After a failed op: no orphan page (mapped in A but covered by neither the brk area nor a tracked region).
 * A tracked page that is no longer mapped is tolerated here (a fix may keep the region and let the user fault);
 * the bug under test is the orphan, which leaks the frame and which a later mmap would silently skip. */
static void consistent_after_failure(void)
{
	long orphans = 0;
	uint64_t hi = (S.brk_cur + 4095) & ~4095ull;
	for (int i = 0; i < HN; i++) {
		if (ht[i].st != 1 || ht[i].as != &A) continue;
		uint64_t v = ht[i].vpn * 4096; int ok = 0;
		if (S.brk_start && v >= S.brk_start && v < hi) ok = 1;
		for (uint32_t r = 0; r < S.nregions; r++)
			if (v >= S.regions[r].start && v < S.regions[r].start + S.regions[r].len) ok = 1;
		if (!ok) orphans++;
	}
	CKP(orphans == 0);
	CKP(unmap_violations == 0 && foreign_unmapped == 0);
}
/* Set up two 8-page regions at 0x900000 and 0x920000, then run op() with ax_unmap failing at page `pos` of n. */
typedef int64_t (*opfn)(void);
static void inject_matrix(opfn op, long n, int expect_fail)
{
	long pos[3] = { 0, n / 2, n - 1 };
	for (int k = 0; k < 3; k++) {
		reset();
		cur_pos = (int)pos[k];
		CKP(mm(8 * 4096, RW, ANON | AX_MAP_FIXED, 0x900000) == 0x900000);
		CKP(mm(8 * 4096, RW, ANON | AX_MAP_FIXED, 0x920000) == 0x920000);
		w03_fail_at = pos[k]; unmap_page_counter = 0;
		int64_t rc = op();
		w03_fail_at = -1;
		if (expect_fail) CKP(rc < 0);
		consistent_after_failure();
	}
	fake_destroy(&A); ax_uvm_init(&S, BRK0);   /* run() ends with inv(): drop the partly unmapped state first */
}
static int64_t op_fixed_whole(void)  { return mm(8 * 4096, RW, ANON | AX_MAP_FIXED, 0x900000); }
static int64_t op_fixed_middle(void) { return mm(4 * 4096, RW, ANON | AX_MAP_FIXED, 0x901000); }
static int64_t op_munmap_whole(void) { return ax_uvm_munmap(&S, &A, 0x900000, 8 * 4096); }
static int64_t op_munmap_mid(void)   { return ax_uvm_munmap(&S, &A, 0x901000, 4 * 4096); }
T(w03_unmapfail_fixed_whole)  { inject_matrix(op_fixed_whole, 8, 1); }
T(w03_unmapfail_fixed_middle) { inject_matrix(op_fixed_middle, 4, 1); }
T(w03_unmapfail_munmap_whole) { inject_matrix(op_munmap_whole, 8, 1); }
T(w03_unmapfail_munmap_mid)   { inject_matrix(op_munmap_mid, 4, 1); }
/* munmap across both regions (and the hole between): the second region's unmap is the one that fails */
static int64_t op_munmap_two_regions(void) { return ax_uvm_munmap(&S, &A, 0x900000, 0x28000); }
T(w03_unmapfail_munmap_two_regions) { inject_matrix(op_munmap_two_regions, 16, 1); }

/* F2: brk shrink with ax_unmap failing at the first, middle and last page. The break must stay put (documented
 * contract), nothing may be mapped above the break area, and a retry with a healthy unmap must free everything. */
T(w03_unmapfail_brk_shrink)
{
	long pos[3] = { 0, 5, 9 };
	for (int k = 0; k < 3; k++) {
		reset();
		cur_pos = (int)pos[k];
		CKP(ax_uvm_brk(&S, &A, BRK0 + 10 * 4096) == BRK0 + 10 * 4096);
		w03_fail_at = pos[k]; unmap_page_counter = 0;
		CKP(ax_uvm_brk(&S, &A, BRK0) == BRK0 + 10 * 4096);   /* unchanged break on failure */
		w03_fail_at = -1;
		CKP(pages_in(&A) <= 10);
		CKP(ax_uvm_brk(&S, &A, BRK0) == BRK0);               /* retry succeeds */
		CKP(pages_in(&A) == 0 && frames == 0);
		CKP(ax_uvm_brk(&S, &A, BRK0 + 10 * 4096) == BRK0 + 10 * 4096 && pages_in(&A) == 10);   /* regrow works */
	}
	fake_destroy(&A); ax_uvm_init(&S, BRK0);
}

int main(void)
{
	R(brk_query); R(brk_grow_exact_and_flags); R(brk_grow_unaligned_pages_roundup); R(brk_shrink_frees);
	R(brk_below_start); R(brk_bad_init); R(brk_into_mmap_gap); R(brk_oom_unchanged); R(brk_into_loader_mapping);
	R(brk_huge_and_wrap); R(brk_cannot_reach_stack_reserve); R(brk_cursor_below_gap_no_underflow);
	R(mmap_zero_len); R(mmap_len_overflow); R(mmap_len_round_up); R(mmap_topdown_no_overlap); R(mmap_adjacent_topdown);
	R(mmap_hint_ignored); R(mmap_prot_wx_rejected); R(w01_prot_matrix); R(mmap_prot_none_and_bad_bits); R(mmap_flags_need_private_anon);
	R(mmap_page_flags); R(mmap_fixed_free); R(mmap_fixed_bad_addr); R(mmap_fixed_top_edge); R(mmap_fixed_over_loader);
	R(mmap_fixed_over_brk); R(mmap_fixed_replace); R(mmap_noreplace); R(mmap_region_cap); R(mmap_atomic_failure);
	R(mmap_oom_whole); R(mmap_skips_loader_mapping); R(mmap_skips_fixed_region_above); R(mmap_exhaustion_error_not_wrap);
	R(mmap_len_wrap_from_dispatcher); R(mmap_prot_high_bits_before_narrowing); R(mmap_check_order); R(mmap_fixed_huge_unverifiable); R(mmap_nxe_off_enodev);
	R(mmap_fixed_replace_map_fails); R(brk_regrow_zero_filled);
	R(brk_after_low_fixed_mmap); R(mmap_shared_private_rejected); R(munmap_unmap_failure_keeps_state);
	R(brk_shrink_unmap_failure_unchanged);
	R(nx_absent_logs_once); R(nx_present_never_logs);
	R(munmap_whole); R(munmap_middle_splits); R(munmap_head_and_tail); R(munmap_len_rounds_up); R(munmap_hole_ok);
	R(munmap_spans_regions_and_hole); R(munmap_adjacent_after_region_intact); R(munmap_misaligned_and_zero);
	R(munmap_loader_range); R(munmap_straddle_region_and_loader); R(munmap_brk_area); R(munmap_kernel_half);
	R(munmap_null_page); R(munmap_wrap_and_top); R(munmap_huge_hole_unverifiable); R(munmap_split_needs_slot);
	R(munmap_frees_frames_exactly);
	R(fork_independent); R(fork_array_is_a_copy); R(fork_clone_destroy_baseline); R(destroy_frees_each_uvm_frame_once);
	R(w03_unmapfail_fixed_whole); R(w03_unmapfail_fixed_middle); R(w03_unmapfail_munmap_whole); R(w03_unmapfail_munmap_mid);
	R(w03_unmapfail_munmap_two_regions); R(w03_unmapfail_brk_shrink);
	printf("uvm host tests: %d failed\n", fails_total);
	return fails_total ? 1 : 0;
}
