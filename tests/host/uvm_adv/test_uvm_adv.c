/* SPDX-License-Identifier: MIT */
/* ADVERSARIAL host suite for kernel/mm/uvm.c (T048, L04-W03). Independent of tests/host/uvm (W08: happy paths).
 * Own fake map backend: counts frames, models dirty recycled frames (ax_map_alloc zeroes, as the real one),
 * records EVERY ax_unmap range, can fail the k-th page allocation. Host only: nothing here ran in QEMU.
 * Case names are the mutant kill names (run.sh). Output lines: "PASS name" / "FAIL name". */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ax/uvm.h>
#include <ax/paging.h>
#include <ax/user_range.h>
#include <ax/abi_types.h>
#include <ax/syscall.h>
#include <ax/mm_cpu.h>

#define PG 4096ull
#define MAXU AX_USER_RANGE_MAX
#define MINU AX_USER_RANGE_MIN
#define RW (AX_PROT_READ | AX_PROT_WRITE)
#define ANON (AX_MAP_PRIVATE | AX_MAP_ANONYMOUS)
#define BRK0 0x400000ull

/* ---------------- fake backend ---------------- */
struct ax_aspace { int id; };
bool ax_mm_cpu_nx_enabled = true;
static int log_calls;
void ax_log(int level, const char *fmt, ...) { (void)level; (void)fmt; log_calls++; }

#define HN 65536
struct pg { struct ax_aspace *as; uint64_t vpn; int st; int foreign; uint32_t flags; uint32_t frame; };
static struct pg ht[HN];
#define NFR 70000
static uint8_t frame_data[NFR];
static uint32_t free_stack[NFR]; static long nfree, nextframe;
static long frames_live, frame_cap, inject_at, alloc_counter;
static int map_calls, unmap_calls, map_wx, unmap_violations, foreign_unmapped;
static uint32_t last_flags;
#define ULOG 8192
static struct { uint64_t v, l; } ulog[ULOG]; static int nulog;

static struct pg *find(struct ax_aspace *as, uint64_t vpn)
{
	uint64_t h = (vpn * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)as) % HN;
	for (int i = 0; i < HN; i++) {
		struct pg *e = &ht[(h + i) % HN];
		if (e->st == 0) return NULL;
		if (e->st == 1 && e->as == as && e->vpn == vpn) return e;
	}
	return NULL;
}
static struct pg *slot(struct ax_aspace *as, uint64_t vpn)
{
	uint64_t h = (vpn * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)as) % HN;
	for (int i = 0; i < HN; i++) { struct pg *e = &ht[(h + i) % HN]; if (e->st != 1) return e; }
	fprintf(stderr, "fake table full\n"); _exit(70);
}
static uint32_t frame_get(int zero)
{
	uint32_t f;
	if (nfree) f = free_stack[--nfree]; else { f = (uint32_t)nextframe++; if (nextframe >= NFR) _exit(71); frame_data[f] = 0xA5; }
	if (zero) frame_data[f] = 0;           /* ax_map_alloc uses AX_ALLOC_ZERO */
	frames_live++;
	return f;
}
static void put(struct ax_aspace *as, uint64_t vpn, int foreign, uint32_t flags)
{
	struct pg *e = slot(as, vpn);
	e->as = as; e->vpn = vpn; e->st = 1; e->foreign = foreign; e->flags = flags; e->frame = frame_get(!foreign);
}
static void del(struct pg *e) { e->st = 2; free_stack[nfree++] = e->frame; frames_live--; }   /* content stays DIRTY in the pool */

int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags)
{
	map_calls++;
	if ((flags & AX_MAP_WRITE) && (flags & AX_MAP_EXEC)) { map_wx++; return -22; }
	if ((virt | len) & 0xFFF || len == 0 || virt < AX_USER_MIN || virt + len < virt || virt + len > AX_USER_MAX) return -22;
	if (!(flags & AX_MAP_USER) || (flags & (AX_MAP_GLOBAL | AX_MAP_HUGE | AX_MAP_UNCACHED | AX_MAP_WC))) return -22;
	uint64_t n = len / PG;
	for (uint64_t i = 0; i < n; i++) {
		int rc = 0;
		if (find(as, virt / PG + i)) rc = -17;
		else if (inject_at >= 0 && alloc_counter++ == inject_at) rc = -12;
		else if (frames_live >= frame_cap) rc = -12;
		if (rc) { for (uint64_t j = 0; j < i; j++) del(find(as, virt / PG + j)); return rc; }   /* real code rolls back too */
		put(as, virt / PG + i, 0, flags);
	}
	last_flags = flags;
	return 0;
}
int ax_unmap_user(struct ax_aspace *as, uint64_t virt, size_t len)
{
	unmap_calls++;
	if (nulog < ULOG) { ulog[nulog].v = virt; ulog[nulog].l = len; nulog++; }
	if ((virt & 0xFFF) || (len & 0xFFF) || len == 0 || virt < MINU || virt + len < virt || virt + len > MAXU) {
		unmap_violations++;   /* null page, kernel half, wrap, or the AX_USER_MAX guard: the contract says uvm never asks */
		return -22;
	}
	for (uint64_t i = 0; i < len / PG; i++) {
		struct pg *e = find(as, virt / PG + i);
		if (e) { if (e->foreign) foreign_unmapped++; del(e); }
	}
	return 0;
}
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	struct pg *e = find(as, virt / PG);
	if (!e) return -2;
	if (phys) *phys = 0x1000;
	if (flags) *flags = e->flags;
	return 0;
}
static void loader_map(struct ax_aspace *as, uint64_t virt, uint64_t pages)
{ for (uint64_t i = 0; i < pages; i++) put(as, virt / PG + i, 1, AX_MAP_USER); }
static long own_pages(struct ax_aspace *as)
{ long n = 0; for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == as && !ht[i].foreign) n++; return n; }
static long all_pages(struct ax_aspace *as)
{ long n = 0; for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == as) n++; return n; }
static void poke(struct ax_aspace *as, uint64_t va, uint8_t b) { struct pg *e = find(as, va / PG); if (e) frame_data[e->frame] = b; }
static int peek(struct ax_aspace *as, uint64_t va) { struct pg *e = find(as, va / PG); return e ? frame_data[e->frame] : -1; }
static void poke_range(struct ax_aspace *as, uint64_t va, uint64_t n, uint8_t b) { for (uint64_t i = 0; i < n; i++) poke(as, va + i * PG, b); }
static int all_zero(struct ax_aspace *as, uint64_t va, uint64_t n) { for (uint64_t i = 0; i < n; i++) if (peek(as, va + i * PG) != 0) return 0; return 1; }
static void fake_destroy(struct ax_aspace *as) { for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == as) del(&ht[i]); }
static void fake_clone(struct ax_aspace *p, struct ax_aspace *c)
{
	for (int i = 0; i < HN; i++) if (ht[i].st == 1 && ht[i].as == p) {
		uint64_t v = ht[i].vpn; int fo = ht[i].foreign; uint32_t fl = ht[i].flags, src = ht[i].frame;
		put(c, v, fo, fl); frame_data[find(c, v)->frame] = frame_data[src];
	}
}

/* ---------------- harness ---------------- */
static int fails_total, cur_fail;
#define CK(c) do { if (!(c)) { cur_fail++; printf("  check failed line %d: %s\n", __LINE__, #c); } } while (0)
static struct ax_aspace A = { 1 }, B = { 2 };
static struct ax_uvm_state S, S2;
static void reset(void)
{
	memset(ht, 0, sizeof ht); memset(frame_data, 0, sizeof frame_data);
	nfree = 0; nextframe = 0; frames_live = 0; frame_cap = 6000; inject_at = -1; alloc_counter = 0;
	map_calls = unmap_calls = map_wx = unmap_violations = foreign_unmapped = log_calls = nulog = 0;
	ax_mm_cpu_nx_enabled = true;
	ax_uvm_init(&S, BRK0);
}
static uint64_t brk_pages(const struct ax_uvm_state *s)
{ return s->brk_start ? (((s->brk_cur + PG - 1) & ~(PG - 1)) - s->brk_start) / PG : 0; }
/* global invariants after EVERY case */
static void inv(const struct ax_uvm_state *s, struct ax_aspace *as)
{
	uint64_t sum = 0;
	CK(s->nregions <= AX_UVM_MAX_REGIONS);
	for (uint32_t i = 0; i < s->nregions; i++) {
		const struct ax_uvm_region *r = &s->regions[i];
		CK(!(r->start & 0xFFF) && r->len && !(r->len & 0xFFF));
		CK(r->start >= MINU && r->start + r->len > r->start && r->start + r->len <= MAXU);
		CK(r->prot != 0 && !(r->prot & ~7u) && (r->prot & 6u) != 6u);
		if (i) CK(s->regions[i - 1].start + s->regions[i - 1].len <= r->start);
		sum += r->len / PG;
		if (r->len <= 512 * PG) for (uint64_t p = 0; p < r->len; p += PG) { struct pg *e = find(as, (r->start + p) / PG); CK(e && !e->foreign); }
	}
	CK((uint64_t)own_pages(as) == sum + brk_pages(s));   /* no leaked frame, no page without bookkeeping */
	CK(unmap_violations == 0); CK(foreign_unmapped == 0); CK(map_wx == 0);
	for (int i = 0; i < nulog; i++) {   /* the recorded ax_unmap ranges never leave the user range */
		CK(ulog[i].v >= MINU && ulog[i].l && ulog[i].v + ulog[i].l > ulog[i].v && ulog[i].v + ulog[i].l <= MAXU);
		CK(ulog[i].v < 0x0000800000000000ull);
	}
}
typedef void (*tfn)(void);
static void run(const char *name, tfn f)
{
	cur_fail = 0; reset(); printf("RUN %s\n", name); fflush(stdout); f(); inv(&S, &A);
	if (cur_fail) { printf("FAIL %s\n", name); fails_total++; } else printf("PASS %s\n", name);
}
#define T(n) static void n(void)
#define R(n) run(#n, n)
static int64_t mm(uint64_t len, uint64_t prot, uint64_t flags, uint64_t hint) { return ax_uvm_mmap(&S, &A, hint, len, prot, flags); }
static int64_t um(uint64_t a, uint64_t l) { return ax_uvm_munmap(&S, &A, a, l); }
static int has_region(uint64_t st, uint64_t ln) { for (uint32_t i = 0; i < S.nregions; i++) if (S.regions[i].start == st && S.regions[i].len == ln) return 1; return 0; }
#define E(x) (-(int64_t)(x))

/* ---------------- prot / flags ---------------- */
T(prot_matrix)
{
	for (uint64_t p = 0; p < 8; p++) {
		int64_t r = mm(PG, p, ANON, 0);
		if (p == 0 || p == 6 || p == 7) { CK(r == E(AX_EINVAL)); continue; }   /* PROT_NONE and every W+X combination */
		CK(r > 0);
		uint32_t want = AX_MAP_USER | ((p & AX_PROT_WRITE) ? AX_MAP_WRITE : 0) | ((p & AX_PROT_EXEC) ? AX_MAP_EXEC : 0);
		CK(last_flags == want);
		CK(!((last_flags & AX_MAP_WRITE) && (last_flags & AX_MAP_EXEC)));
	}
	CK(own_pages(&A) == 5);
}
T(prot_high_bits)
{
	for (int b = 3; b < 64; b++) {
		CK(mm(PG, (1ull << b) | RW, ANON, 0) == E(AX_EINVAL));
		CK(mm(PG, (1ull << b) | AX_PROT_READ, ANON | AX_MAP_FIXED, 0x10000000) == E(AX_EINVAL));
	}
	CK(mm(PG, 0x100000000ull | AX_PROT_READ | AX_PROT_WRITE | AX_PROT_EXEC, ANON, 0) == E(AX_EINVAL));
	CK(mm(PG, 0x100000000ull, ANON, 0) == E(AX_EINVAL));   /* low 32 bits are PROT_NONE */
	CK(mm(PG, ~0ull, ANON, 0) == E(AX_EINVAL));
	CK(map_calls == 0 && frames_live == 0 && S.nregions == 0);
}
T(prot_wx_never_reaches_map)
{
	CK(mm(PG, AX_PROT_WRITE | AX_PROT_EXEC, ANON, 0) == E(AX_EINVAL));
	CK(mm(PG, RW | AX_PROT_EXEC, ANON | AX_MAP_FIXED, 0x20000000) == E(AX_EINVAL));
	CK(map_calls == 0);
	CK(ax_uvm_brk(&S, &A, BRK0 + PG) == BRK0 + PG);
	CK(last_flags == (AX_MAP_USER | AX_MAP_WRITE));   /* brk is RW and NX, never X */
}
T(flags_matrix)
{
	CK(mm(PG, RW, 0, 0) == E(AX_EINVAL));
	CK(mm(PG, RW, AX_MAP_PRIVATE, 0) == E(AX_EINVAL));
	CK(mm(PG, RW, AX_MAP_ANONYMOUS, 0) == E(AX_EINVAL));
	CK(mm(PG, RW, AX_MAP_FIXED, 0x20000000) == E(AX_EINVAL));
	CK(map_calls == 0);
	CK(mm(PG, RW, ANON | 0x8000, 0) > 0);              /* unknown flag bits are ignored (Linux does) */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED | AX_MAP_FIXED_NOREPLACE, 0x30000000) == 0x30000000);
}

/* ---------------- len ---------------- */
T(len_wrap_and_bounds)
{
	uint64_t bad[] = { 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFFFFEull, 0xFFFFFFFFFFFFF800ull, 0xFFFFFFFFFFFFF001ull, 0xFFFFFFFFFFFFF000ull + 1,
	                   0xFFFFFFFFFFFFF000ull, 0x8000000000000000ull, 0x0000800000000000ull, MAXU - MINU + 1, MAXU };
	for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		CK(mm(bad[i], RW, ANON, 0) == E(AX_ENOMEM));
		CK(mm(bad[i], RW, ANON | AX_MAP_FIXED, 0x10000000) == E(AX_ENOMEM));
		CK(mm(bad[i], RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x10000000) == E(AX_ENOMEM));
		CK(um(0x10000000, bad[i]) == E(AX_EINVAL));
	}
	CK(map_calls == 0 && unmap_calls == 0 && frames_live == 0 && S.nregions == 0);
}
T(len_zero_and_rounding)
{
	CK(mm(0, RW, ANON, 0) == E(AX_EINVAL));
	CK(mm(0, RW, ANON | AX_MAP_FIXED, 0x10000000) == E(AX_EINVAL));
	CK(um(0x10000000, 0) == E(AX_EINVAL));
	CK(map_calls == 0 && unmap_calls == 0);
	int64_t a = mm(1, RW, ANON, 0), b = mm(PG + 1, RW, ANON, 0);   /* round UP */
	CK(a > 0 && b > 0);
	CK(has_region((uint64_t)a, PG) && has_region((uint64_t)b, 2 * PG));
	CK(um((uint64_t)b, PG + 1) == 0);                               /* munmap rounds up too: the whole 2 pages go */
	CK(!has_region((uint64_t)b, 2 * PG) && own_pages(&A) == 1);
}

/* ---------------- FIXED errno order, NOREPLACE, special areas ---------------- */
T(fixed_errno_order)
{
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x1001) == E(AX_EINVAL));                  /* misaligned beats below-MIN */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x8000) == E(AX_EPERM));                   /* aligned but below MIN */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0) == E(AX_EPERM));                        /* null page */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0xF000) == E(AX_EPERM));
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, MAXU) == E(AX_ENOMEM));                    /* the guard page */
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED, MAXU - PG) == E(AX_ENOMEM));           /* ends in the guard */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0xFFFF800000000000ull) == E(AX_ENOMEM));  /* kernel half: not EPERM */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0xFFFFFFFFFFFFF000ull) == E(AX_ENOMEM));
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x0000800000000000ull) == E(AX_ENOMEM));   /* non canonical hole start */
	CK(mm(0xFFFFFFFFFFFFFFFFull, RW, ANON | AX_MAP_FIXED, 0x8000) == E(AX_ENOMEM));   /* len bound beats EPERM */
	CK(mm(0, RW, ANON | AX_MAP_FIXED, 0x8000) == E(AX_EINVAL));                   /* len 0 beats EPERM */
	CK(mm(PG, AX_PROT_WRITE | AX_PROT_EXEC, ANON | AX_MAP_FIXED, 0x8000) == E(AX_EINVAL));   /* prot beats EPERM */
	CK(mm(PG, RW, AX_MAP_FIXED, 0x8000) == E(AX_EINVAL));                         /* flags beat EPERM */
	CK(map_calls == 0 && frames_live == 0 && S.nregions == 0);
}
T(noreplace_eexist)
{
	int64_t r = mm(4 * PG, RW, ANON | AX_MAP_FIXED, 0x40000000);
	CK(r == 0x40000000);
	long before = frames_live;
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x40000000) == E(AX_EEXIST));
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x40003000) == E(AX_EEXIST));      /* last page */
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x3FFFF000) == E(AX_EEXIST));  /* straddles the start */
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x40003000) == E(AX_EEXIST));  /* straddles the end */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x40004000) == 0x40004000);       /* adjacent is fine */
	CK(frames_live == before + 1);
	ax_uvm_brk(&S, &A, BRK0 + 3 * PG);
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, BRK0 + PG) == E(AX_EEXIST));       /* over brk */
	loader_map(&A, 0x600000, 4);
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x601000) == E(AX_EEXIST));        /* over loader */
}
T(fixed_over_brk_and_loader_enomem)
{
	ax_uvm_brk(&S, &A, BRK0 + 3 * PG);
	long f = frames_live;
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, BRK0) == E(AX_ENOMEM));
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, BRK0 + 2 * PG) == E(AX_ENOMEM));
	CK(mm(4 * PG, RW, ANON | AX_MAP_FIXED, BRK0 - PG) == E(AX_ENOMEM));              /* straddles brk start */
	loader_map(&A, 0x600000, 4); f = frames_live;
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x602000) == E(AX_ENOMEM));
	CK(mm(8 * PG, RW, ANON | AX_MAP_FIXED, 0x5FE000) == E(AX_ENOMEM));               /* straddles the loader range */
	CK(frames_live == f && unmap_calls == 0 && S.nregions == 0);                      /* nothing cut, nothing unmapped */
	loader_map(&A, MAXU - 8 * 1024 * 1024, 2048);                                      /* a stack reserve of loader pages */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, MAXU - 4 * PG) == E(AX_ENOMEM));
}
T(overlap_detected_replace)
{
	CK(mm(3 * PG, RW, ANON | AX_MAP_FIXED, 0x50000000) == 0x50000000);
	poke_range(&A, 0x50000000, 3, 0x77);
	CK(mm(PG, AX_PROT_READ | AX_PROT_EXEC, ANON | AX_MAP_FIXED, 0x50001000) == 0x50001000);   /* replace the middle page */
	CK(peek(&A, 0x50000000) == 0x77 && peek(&A, 0x50002000) == 0x77);                 /* neighbours keep their data */
	CK(peek(&A, 0x50001000) == 0);                                                    /* the new page is zero, not the old data */
	CK(S.nregions == 3 && has_region(0x50000000, PG) && has_region(0x50001000, PG) && has_region(0x50002000, PG));
	CK(own_pages(&A) == 3 && frames_live == 3);
	int ok = 0; for (int i = 0; i < nulog; i++) if (ulog[i].v == 0x50001000 && ulog[i].l == PG) ok = 1;
	CK(ok);                                                                           /* exactly the middle page was unmapped */
}

/* ---------------- munmap ---------------- */
T(munmap_holes_and_args)
{
	CK(um(0x70000000, 16 * PG) == 0);                       /* hole: success, nothing unmapped */
	CK(unmap_calls == 0);
	CK(um(0x70000001, PG) == E(AX_EINVAL));
	CK(um(0x70000000 + 0x10, PG) == E(AX_EINVAL));
}
T(munmap_range_validation)
{
	mm(PG, RW, ANON, 0);
	uint64_t as_[] = { 0, PG, 0xF000, 0xFFFF800000000000ull, 0xFFFFFFFFFFFFF000ull, 0x0000800000000000ull, 0x00007FFFFFFFF000ull, 0xFFFFFFFFFFFFFFFFull, 0x1 };
	for (unsigned i = 0; i < sizeof as_ / sizeof as_[0]; i++) {
		CK(um(as_[i], PG) == E(AX_EINVAL));
		CK(um(as_[i], 4 * PG) == E(AX_EINVAL));
	}
	CK(um(MAXU - PG, 2 * PG) == E(AX_EINVAL));              /* ends in the guard */
	CK(um(0x00007FFFFFFFE000ull, 0x2000) == E(AX_EINVAL));
	CK(um(0xFFFF800000000000ull, 0x1000000) == E(AX_EINVAL));
	CK(um(0x10000, MAXU) == E(AX_EINVAL));
	CK(unmap_calls == 0 && S.nregions == 1);                /* nothing was passed to the backend */
}
T(munmap_loader_and_brk_refused)
{
	loader_map(&A, 0x600000, 4);
	int64_t m = mm(2 * PG, RW, ANON | AX_MAP_FIXED, 0x700000); CK(m == 0x700000);
	ax_uvm_brk(&S, &A, BRK0 + 2 * PG);
	long f = frames_live;
	CK(um(0x600000, 4 * PG) == E(AX_EINVAL));
	CK(um(0x5FF000, 3 * PG) == E(AX_EINVAL));
	CK(um(BRK0, PG) == E(AX_EINVAL));
	CK(um(BRK0 - PG, 2 * PG) == E(AX_EINVAL));
	CK(frames_live == f && unmap_calls == 0);              /* every refusal above unmapped NOTHING */
	CK(um(0x6FF000, 4 * PG) == 0);                         /* hole + own region + hole: fine, only the region goes */
	CK(frames_live == f - 2 && S.nregions == 0 && own_pages(&A) == 2);
}
T(munmap_straddle_region_and_loader_is_atomic)
{
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED, 0x700000) == 0x700000);
	loader_map(&A, 0x702000, 2);
	long f = frames_live; int uc = unmap_calls;
	CK(um(0x700000, 4 * PG) == E(AX_EINVAL));
	CK(frames_live == f && unmap_calls == uc && has_region(0x700000, 2 * PG));      /* NOTHING unmapped */
}
T(munmap_split_subrange)
{
	CK(mm(8 * PG, RW, ANON | AX_MAP_FIXED, 0x700000) == 0x700000);
	poke_range(&A, 0x700000, 8, 0x66);
	CK(um(0x702000, 3 * PG) == 0);
	CK(S.nregions == 2 && has_region(0x700000, 2 * PG) && has_region(0x705000, 3 * PG));
	CK(peek(&A, 0x702000) == -1 && peek(&A, 0x704000) == -1 && peek(&A, 0x701000) == 0x66 && peek(&A, 0x705000) == 0x66);
	CK(own_pages(&A) == 5);
	CK(um(0x700000, 8 * PG) == 0);                           /* across a hole and both pieces */
	CK(S.nregions == 0 && own_pages(&A) == 0);
	CK(frames_live == 0);
}
T(munmap_region_table_full)
{
	for (uint32_t i = 0; i < AX_UVM_MAX_REGIONS; i++) CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x10000000ull + 2ull * i * PG) > 0);
	CK(S.nregions == AX_UVM_MAX_REGIONS);
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));                 /* 65th */
	CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x20000000) == E(AX_ENOMEM));
	CK(mm(PG, RW, ANON | AX_MAP_FIXED_NOREPLACE, 0x20000000) == E(AX_ENOMEM));
	/* a region that would need a split slot */
	S.nregions = AX_UVM_MAX_REGIONS - 1; (void)S.nregions;
	S.nregions = AX_UVM_MAX_REGIONS;
	reset();
	CK(mm(8 * PG, RW, ANON | AX_MAP_FIXED, 0x700000) == 0x700000);
	for (uint32_t i = 1; i < AX_UVM_MAX_REGIONS; i++) CK(mm(PG, RW, ANON | AX_MAP_FIXED, 0x10000000ull + 2ull * i * PG) > 0);
	CK(S.nregions == AX_UVM_MAX_REGIONS);
	long f = frames_live; int uc = unmap_calls; uint32_t n = S.nregions;
	CK(um(0x702000, PG) == E(AX_ENOMEM));                    /* the split needs one more slot */
	CK(frames_live == f && unmap_calls == uc && S.nregions == n);
	CK(um(0x700000, PG) == 0);                               /* a cut from the edge needs none */
}

/* ---------------- brk ---------------- */
T(brk_zero_fill_regrow)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 8 * PG) == BRK0 + 8 * PG);
	CK(all_zero(&A, BRK0, 8));
	poke_range(&A, BRK0, 8, 0xCC);
	CK(ax_uvm_brk(&S, &A, BRK0 + 2 * PG) == BRK0 + 2 * PG);
	CK(own_pages(&A) == 2 && peek(&A, BRK0 + 2 * PG) == -1);   /* shrink really unmapped the tail */
	CK(ax_uvm_brk(&S, &A, BRK0 + 8 * PG) == BRK0 + 8 * PG);
	CK(peek(&A, BRK0) == 0xCC && peek(&A, BRK0 + PG) == 0xCC);  /* the kept pages keep data */
	CK(all_zero(&A, BRK0 + 2 * PG, 6));                          /* the regrown tail does NOT show the old data */
	CK(ax_uvm_brk(&S, &A, BRK0) == BRK0 && own_pages(&A) == 0 && frames_live == 0);
	CK(ax_uvm_brk(&S, &A, BRK0 + 3 * PG) == BRK0 + 3 * PG && all_zero(&A, BRK0, 3));
}
T(brk_shrink_unaligned_boundary)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 3 * PG + 1) == BRK0 + 3 * PG + 1 && own_pages(&A) == 4);
	poke_range(&A, BRK0, 4, 0xDD);
	CK(ax_uvm_brk(&S, &A, BRK0 + 3 * PG) == BRK0 + 3 * PG && own_pages(&A) == 3);
	CK(ax_uvm_brk(&S, &A, BRK0 + 3 * PG + 1) == BRK0 + 3 * PG + 1 && own_pages(&A) == 4);
	CK(peek(&A, BRK0 + 3 * PG) == 0);
}
T(brk_hostile_values)
{
	uint64_t v[] = { 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFF000ull, 0x8000000000000000ull, 0xFFFF800000000000ull, 0x0000800000000000ull,
	                 MAXU + 1, MAXU, MAXU - 1, MAXU - PG, 1, BRK0 - 1, BRK0 - PG, 0xFFF };
	uint64_t cur = ax_uvm_brk(&S, &A, 0);
	CK(cur == BRK0);
	for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) CK(ax_uvm_brk(&S, &A, v[i]) == cur);
	CK(map_calls == 0 && unmap_calls == 0 && frames_live == 0);
	CK(ax_uvm_brk(&S, &A, BRK0 + 2 * PG) == BRK0 + 2 * PG);
	for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) CK(ax_uvm_brk(&S, &A, v[i]) == BRK0 + 2 * PG);
	CK(own_pages(&A) == 2);
}
T(brk_collision_with_mmap)
{
	int64_t m = mm(4 * PG, RW, ANON, 0);
	CK(m > 0);
	uint64_t lowest = (uint64_t)m;
	CK(ax_uvm_brk(&S, &A, lowest) == BRK0);                               /* straight into the region */
	CK(ax_uvm_brk(&S, &A, lowest - AX_UVM_BRK_GAP + 1) == BRK0);          /* rounds into the gap */
	CK(ax_uvm_brk(&S, &A, MAXU - PG) == BRK0);                            /* near the top / stack reserve */
	CK(ax_uvm_brk(&S, &A, MAXU - 8 * 1024 * 1024) == BRK0);
	CK(own_pages(&A) == 4 && map_calls == 1);
	S.mmap_cursor = BRK0 + AX_UVM_BRK_GAP + 8 * PG;                       /* hostile cursor close to brk */
	CK(ax_uvm_brk(&S, &A, BRK0 + 8 * PG + 1) == BRK0);
	CK(ax_uvm_brk(&S, &A, BRK0 + 8 * PG) == BRK0 + 8 * PG);               /* exactly up to the gap is fine */
	S.mmap_cursor = 0;
	CK(ax_uvm_brk(&S, &A, BRK0 + 9 * PG) == BRK0 + 8 * PG);               /* garbage cursor: never underflow */
	S.mmap_cursor = 0x1000;
	CK(ax_uvm_brk(&S, &A, BRK0 + 9 * PG) == BRK0 + 8 * PG);
}
T(brk_never_inside_stack_reserve)
{
	loader_map(&A, MAXU - 8 * 1024 * 1024, 2048);
	uint64_t top = ax_uvm_brk(&S, &A, MAXU - 8 * 1024 * 1024);           /* the first stack page */
	CK(top == BRK0);
	CK(ax_uvm_brk(&S, &A, MAXU) == BRK0);
	S.mmap_cursor = MAXU;                                                 /* even a corrupt cursor cannot be used to reach it: */
	CK(ax_uvm_brk(&S, &A, MAXU - 4 * PG) == BRK0 || foreign_unmapped == 0);
	CK(foreign_unmapped == 0);
}
T(brk_alloc_failure_is_clean)
{
	for (int k = 0; k < 4; k++) {
		reset(); inject_at = k;
		CK(ax_uvm_brk(&S, &A, BRK0 + 4 * PG) == BRK0);
		CK(frames_live == 0 && own_pages(&A) == 0 && S.brk_cur == BRK0);
		inject_at = -1;
		CK(ax_uvm_brk(&S, &A, BRK0 + 4 * PG) == BRK0 + 4 * PG);
		inv(&S, &A);
	}
}
T(brk_invalid_start)
{
	uint64_t bad[] = { 0, 0x400001, 0xFFFF800000000000ull, MAXU, MAXU + PG, 0x8000, 0xFFFFFFFFFFFFF000ull };
	for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		ax_uvm_init(&S, bad[i]);
		uint64_t q = ax_uvm_brk(&S, &A, 0);
		CK(ax_uvm_brk(&S, &A, 0x500000) == q);
		CK(ax_uvm_brk(&S, &A, bad[i] + PG) == q);
		CK(mm(PG, RW, ANON, 0) > 0);                         /* mmap still works */
		ax_uvm_munmap(&S, &A, (uint64_t)S.regions[0].start, PG);
	}
	CK(map_calls == 7 && frames_live == 0);
}

/* ---------------- placement / cursor / hint ---------------- */
T(hint_in_kernel_half_ignored)
{
	uint64_t h[] = { 0xFFFF800000000000ull, 0xFFFFFFFFFFFFF000ull, 0x0000800000000000ull, MAXU, 0, 0x1001, 0x10000 };
	for (unsigned i = 0; i < sizeof h / sizeof h[0]; i++) {
		int64_t r = mm(PG, RW, ANON, h[i]);
		CK(r > 0 && (uint64_t)r >= MINU && (uint64_t)r + PG <= MAXU && (uint64_t)r < AX_USER_RANGE_MAX);
		CK((uint64_t)r < 0x0000800000000000ull);
	}
	CK(unmap_violations == 0);
}
T(cursor_hostile_values)
{
	S.mmap_cursor = MAXU;                                   /* top of the range: placement just below the guard */
	loader_map(&A, MAXU - 8 * 1024 * 1024, 2048);           /* stack reserve already mapped */
	int64_t r = mm(PG, RW, ANON, 0);
	/* v1 limit: skipping a foreign mapping costs one placement step per page (cap 4*MAX_REGIONS), so a corrupt cursor ABOVE a
	 * 2048 page loader range gives ENOMEM. Either answer is safe; the mapping must never land on or above the loader pages. */
	CK(r == E(AX_ENOMEM) || (r > 0 && (uint64_t)r + PG <= MAXU - 8 * 1024 * 1024));
	CK(foreign_unmapped == 0 && own_pages(&A) <= 1);
	reset(); S.mmap_cursor = 0;
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));
	S.mmap_cursor = 0x1000;
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));
	S.mmap_cursor = MINU + PG;                               /* below brk + gap: no room */
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));
	S.mmap_cursor = 0xFFFFFFFFFFFFF000ull;                   /* corrupt: above the range */
	int64_t q = mm(PG, RW, ANON, 0);
	CK(q == E(AX_ENOMEM) || ((uint64_t)q + PG <= MAXU && q > 0));
	CK(map_calls == 0 || last_flags != 0);
}
T(cursor_exhaustion_no_wrap)
{
	S.mmap_cursor = BRK0 + AX_UVM_BRK_GAP + 10 * PG;        /* a tiny window above brk + gap */
	int64_t a = mm(8 * PG, RW, ANON, 0);
	CK(a > 0 && (uint64_t)a >= BRK0 + AX_UVM_BRK_GAP);
	CK(mm(8 * PG, RW, ANON, 0) == E(AX_ENOMEM));
	CK(mm(PG, RW, ANON, 0) > 0);                            /* 10 pages in the window: 8 + 1 + 1 */
	CK(mm(PG, RW, ANON, 0) > 0);
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));
	CK(mm(PG, RW, ANON, 0) == E(AX_ENOMEM));
}
T(mmap_alloc_failure_is_clean)   /* skip-rollback mutant: state must not change when ax_map_alloc fails */
{
	for (int k = 0; k < 4; k++) {
		reset(); inject_at = k;
		uint64_t cur0 = S.mmap_cursor;
		CK(mm(4 * PG, RW, ANON, 0) == E(AX_ENOMEM));
		CK(S.nregions == 0 && S.mmap_cursor == cur0 && frames_live == 0 && own_pages(&A) == 0);
		inject_at = -1;
		int64_t r = mm(4 * PG, RW, ANON, 0);
		CK(r == (int64_t)(cur0 - 4 * PG) && S.nregions == 1);
		inv(&S, &A);
	}
	reset(); frame_cap = 2;
	CK(mm(3 * PG, RW, ANON, 0) == E(AX_ENOMEM) && S.nregions == 0 && frames_live == 0);
}
T(fixed_alloc_failure_state_matches_pages)
{
	CK(mm(4 * PG, RW, ANON | AX_MAP_FIXED, 0x50000000) == 0x50000000);
	poke_range(&A, 0x50000000, 4, 0x42);
	inject_at = 0; alloc_counter = 0;
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED, 0x50001000) == E(AX_ENOMEM));
	CK(peek(&A, 0x50001000) == -1 && peek(&A, 0x50002000) == -1);   /* replaced pages stay gone (documented)... */
	CK(peek(&A, 0x50000000) == 0x42 && peek(&A, 0x50003000) == 0x42);
	CK(S.nregions == 2 && has_region(0x50000000, PG) && has_region(0x50003000, PG));   /* ...and the bookkeeping agrees */
	inject_at = -1;
	CK(mm(2 * PG, RW, ANON | AX_MAP_FIXED, 0x50001000) == 0x50001000 && all_zero(&A, 0x50001000, 2));
}
T(frames_balance_alloc_free)
{
	int64_t a = mm(16 * PG, RW, ANON, 0), b = mm(16 * PG, RW, ANON, 0);
	CK(a > 0 && b > 0 && frames_live == 32);
	poke_range(&A, (uint64_t)a, 16, 0x99); poke_range(&A, (uint64_t)b, 16, 0x98);
	CK(um((uint64_t)a, 16 * PG) == 0 && um((uint64_t)b, 16 * PG) == 0 && frames_live == 0);
	int64_t c = mm(32 * PG, RW, ANON, 0);                    /* recycled dirty frames come back zero */
	CK(c > 0 && all_zero(&A, (uint64_t)c, 32));
}
T(destroy_then_reuse_frames)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 6 * PG) > 0);
	int64_t m = mm(10 * PG, RW, ANON, 0); CK(m > 0);
	poke_range(&A, BRK0, 6, 0xEE); poke_range(&A, (uint64_t)m, 10, 0xEF);
	fake_destroy(&A);                                        /* ax_aspace_destroy: no uvm destroy exists on purpose */
	CK(frames_live == 0 && nfree == 16);
	ax_uvm_init(&S2, BRK0);
	CK(ax_uvm_brk(&S2, &B, BRK0 + 6 * PG) == BRK0 + 6 * PG && all_zero(&B, BRK0, 6));
	int64_t n = ax_uvm_mmap(&S2, &B, 0, 10 * PG, RW, ANON);
	CK(n > 0 && all_zero(&B, (uint64_t)n, 10));
	inv(&S2, &B);
	fake_destroy(&B);
	memset(&S, 0, sizeof S);
	CK(frames_live == 0);
}
T(fork_bookkeeping_independent)
{
	CK(ax_uvm_brk(&S, &A, BRK0 + 4 * PG) > 0);
	int64_t m1 = mm(4 * PG, RW, ANON, 0), m2 = mm(2 * PG, AX_PROT_READ | AX_PROT_EXEC, ANON, 0);
	CK(m1 > 0 && m2 > 0);
	poke_range(&A, (uint64_t)m1, 4, 0x31);
	fake_clone(&A, &B); ax_uvm_fork(&S2, &S);
	CK(S2.nregions == S.nregions && S2.brk_cur == S.brk_cur && S2.mmap_cursor == S.mmap_cursor);
	CK(memcmp(S2.regions, S.regions, sizeof S.regions) == 0);
	CK(peek(&B, (uint64_t)m1) == 0x31);
	/* child: unmap an inherited region, shrink brk, map more */
	CK(ax_uvm_munmap(&S2, &B, (uint64_t)m1, 4 * PG) == 0);
	CK(ax_uvm_brk(&S2, &B, BRK0) == BRK0);
	int64_t c = ax_uvm_mmap(&S2, &B, 0, PG, RW, ANON); CK(c > 0);
	CK(S.nregions == 2 && has_region((uint64_t)m1, 4 * PG) && S.brk_cur == BRK0 + 4 * PG);   /* parent untouched */
	CK(peek(&A, (uint64_t)m1) == 0x31 && own_pages(&A) == 4 + 4 + 2);
	/* parent: munmap, child unaffected */
	CK(um((uint64_t)m2, 2 * PG) == 0);
	CK(S2.nregions == 2); { int h = 0; for (uint32_t i = 0; i < S2.nregions; i++) if (S2.regions[i].start == (uint64_t)m2 && S2.regions[i].len == 2 * PG) h = 1; CK(h); } CK(peek(&B, (uint64_t)m2) == 0);
	inv(&S, &A); inv(&S2, &B);
	fake_destroy(&B);
}
T(nx_log_once)
{
	ax_mm_cpu_nx_enabled = false;
	CK(mm(PG, RW, 0, 0) == E(AX_EINVAL) && log_calls == 0);   /* a refused call is not a first mapping */
	CK(log_calls == 0);
	CK(mm(PG, RW, ANON, 0) > 0);
	CK(log_calls == 1);
	CK(mm(PG, RW, ANON, 0) > 0 && ax_uvm_brk(&S, &A, BRK0 + PG) > 0 && mm(PG, RW, ANON | AX_MAP_FIXED, 0x50000000) > 0);
	CK(log_calls == 1);
	ax_mm_cpu_nx_enabled = true;
}
T(nx_present_never_logs)
{
	CK(mm(PG, RW, ANON, 0) > 0 && ax_uvm_brk(&S, &A, BRK0 + PG) > 0);
	CK(log_calls == 0);
}

/* ---------------- model based hostile sequence ---------------- */
static uint64_t rs = 0x243F6A8885A308D3ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static uint64_t hostile(void)
{
	static const uint64_t sp[] = { 0, 1, PG, 0xF000, 0x10000, BRK0, MAXU - PG, MAXU, MAXU + PG, 0x0000800000000000ull, 0xFFFF800000000000ull,
	                               0xFFFFFFFFFFFFF000ull, 0xFFFFFFFFFFFFFFFFull, 0x8000000000000000ull };
	uint64_t r = rnd();
	switch (r & 3) {
	case 0: return sp[(r >> 8) % (sizeof sp / sizeof sp[0])];
	case 1: return (r >> 8) & 0xFFFFFFF000ull;
	case 2: return ((r >> 8) % 64) * PG;
	default: return 0x10000000ull + ((r >> 8) % 256) * PG;
	}
}
T(model_hostile_sequence)
{
	loader_map(&A, 0x600000, 8);
	loader_map(&A, MAXU - 1024 * PG, 1024);
	for (int i = 0; i < 6000; i++) {
		uint64_t r = rnd(), a = hostile(), l = ((r >> 20) & 1) ? hostile() : ((r >> 24) % 40) * PG + ((r >> 40) & 0xFFF);
		int op = (int)(r % 6);
		if (op == 0) ax_uvm_mmap(&S, &A, a, l, (r >> 30) & 7, ANON | (((r >> 33) & 1) ? AX_MAP_FIXED : 0) | (((r >> 34) & 3) == 0 ? AX_MAP_FIXED_NOREPLACE : 0));
		else if (op == 1) ax_uvm_mmap(&S, &A, a, l, (r >> 30) & 0xFFFFFFFFFull, ANON | AX_MAP_FIXED);
		else if (op == 2 || op == 3) ax_uvm_munmap(&S, &A, a, l);
		else if (op == 4) ax_uvm_brk(&S, &A, ((r >> 44) & 1) ? a : BRK0 + ((r >> 20) % 100) * 1000);
		else ax_uvm_mmap(&S, &A, a, l ? (l & 0xFFFFF) + 1 : 1, RW, ANON);
		if ((i & 63) == 0) { CK(unmap_violations == 0 && foreign_unmapped == 0 && map_wx == 0); if (cur_fail) break; }
		if (i % 500 == 499) { inv(&S, &A); if (cur_fail) break; }
	}
	CK(all_pages(&A) - own_pages(&A) == 8 + 1024);          /* every loader page survived */
}

int main(void)
{
	run("prot_matrix", prot_matrix); run("prot_high_bits", prot_high_bits); run("prot_wx_never_reaches_map", prot_wx_never_reaches_map);
	run("flags_matrix", flags_matrix); run("len_wrap_and_bounds", len_wrap_and_bounds); run("len_zero_and_rounding", len_zero_and_rounding);
	run("fixed_errno_order", fixed_errno_order); run("noreplace_eexist", noreplace_eexist);
	run("fixed_over_brk_and_loader_enomem", fixed_over_brk_and_loader_enomem); run("overlap_detected_replace", overlap_detected_replace);
	run("munmap_holes_and_args", munmap_holes_and_args); run("munmap_range_validation", munmap_range_validation);
	run("munmap_loader_and_brk_refused", munmap_loader_and_brk_refused);
	run("munmap_straddle_region_and_loader_is_atomic", munmap_straddle_region_and_loader_is_atomic);
	run("munmap_split_subrange", munmap_split_subrange); run("munmap_region_table_full", munmap_region_table_full);
	run("brk_zero_fill_regrow", brk_zero_fill_regrow); run("brk_shrink_unaligned_boundary", brk_shrink_unaligned_boundary);
	run("brk_hostile_values", brk_hostile_values); run("brk_collision_with_mmap", brk_collision_with_mmap);
	run("brk_never_inside_stack_reserve", brk_never_inside_stack_reserve); run("brk_alloc_failure_is_clean", brk_alloc_failure_is_clean);
	run("brk_invalid_start", brk_invalid_start);
	run("hint_in_kernel_half_ignored", hint_in_kernel_half_ignored); run("cursor_hostile_values", cursor_hostile_values);
	run("cursor_exhaustion_no_wrap", cursor_exhaustion_no_wrap); run("mmap_alloc_failure_is_clean", mmap_alloc_failure_is_clean);
	run("fixed_alloc_failure_state_matches_pages", fixed_alloc_failure_state_matches_pages);
	run("frames_balance_alloc_free", frames_balance_alloc_free); run("destroy_then_reuse_frames", destroy_then_reuse_frames);
	run("fork_bookkeeping_independent", fork_bookkeeping_independent);
	run("nx_present_never_logs", nx_present_never_logs); run("nx_log_once", nx_log_once);
	run("model_hostile_sequence", model_hostile_sequence);
	printf("uvm_adv: %d case(s) failed\n", fails_total);
	return fails_total ? 1 : 0;
}
