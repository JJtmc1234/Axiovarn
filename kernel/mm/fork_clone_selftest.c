/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test: ax_aspace_clone on a LIVE user address space (T048, L04-W12). Host-tested elsewhere; this is the first
 * run of the clone under real paging and a real ring-3 program. Enable with CFLAGS=-DAX_FORK_CLONE_SELFTEST
 * LDFLAGS=--wrap=kmain (tests/qemu/fork-clone.sh); without the define this file compiles to NOTHING.
 *
 * What it does (all in one boot, serial lines AXV-TEST PASS|FAIL uvm.<name>, END line, isa-debug-exit 0x10 / 0x11):
 *  1. Parent space: text (user RX), data, stack, brk-style and mmap-style pages through ax_map_alloc (owned, zeroed),
 *     one NON-owned shared page (ax_map of a kernel frame), and a 2 MiB owned leaf (ax_walk_map level 2). Each page is
 *     filled with its own pattern through the HHDM alias (ax_translate -> ax_phys_to_virt), never through a user VA.
 *  2. ax_aspace_clone(parent). For every page: same virtual address, DIFFERENT frame for owned pages (same frame for the
 *     shared one), identical flags (text NOT writable, data writable, NX bits preserved), identical bytes; raw PTEs
 *     read with the walker (OWNED bit, leaf level); kernel half of the PML4 identical.
 *  3. A real ring-3 program runs IN THE CHILD: it reads the first qword of every page (what ring 3 sees must be the
 *     parent's original data), overwrites it with a tag, pushes the tag on its stack, and reports through a syscall. The kernel switches
 *     back (the hook longjmps to the test, in the kernel space) and checks: child pages hold the tag, parent pages
 *     are unchanged. Then the same program runs in the PARENT with another tag: the child keeps its tag.
 *     The shared page is the one place both must see the same bytes.
 *  4. ax_aspace_destroy(child): free frame count back to the baseline taken before the clone; then the parent.
 *  5. Real out-of-memory sweep: drain the PMM, give back K frames, try clone: it must fail without leaking and leave the
 *     parent untouched, for K = 0 up to success; plus a parent with a 2 MiB leaf and no order-9 block free.
 * Negative controls are mutants of kernel/mm/aspace.c built in a SCRATCH copy (tests/qemu/fork-clone.sh --mutant NAME);
 * this file is the same in every build. destroy panics if the space is active on this CPU, so the test switches away first.
 * Result: host-tested logic, QEMU/KVM-verified only for what the serial log shows. */
#ifdef AX_FORK_CLONE_SELFTEST
#include <stddef.h>
#include <stdint.h>
#include <ax/arch.h>
#include <ax/serial.h>
#include <ax/printk.h>
#include <ax/gdt.h>
#include <ax/usermode.h>
#include <ax/paging.h>
#include <ax/pmm.h>
#include <ax/pte.h>
#include <ax/walk.h>
#include <ax/string.h>
#if defined(__has_include)
#if __has_include(<ax/uvm.h>)
#include <ax/uvm.h>
#include <ax/abi_types.h>
#define FC_HAVE_UVM 1        /* W08's user brk/mmap/munmap is in the tree: also test ax_uvm_fork on a cloned space */
#endif
#endif

#define PG 4096ull
#define TEXT_VA   0x400000ull
#define DATA_VA   0x401000ull
#define STACK_VA  0x402000ull          /* one page; initial rsp = STACK_VA + PG */
#define BRK_VA    0x403000ull
#define MMAP_VA   0x404000ull
#define SHARED_VA 0x405000ull          /* NON-owned frame */
#define HUGE_VA   0x600000ull          /* 2 MiB leaf, 2 MiB aligned */
#define HUGE_LEN  0x200000ull
#define SYS_REPORT 0x4F4

static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void qemu_exit(int ok) { outb(0xf4, ok ? 0x10 : 0x11); for (;;) __asm__ volatile("cli; hlt"); }

static int fails;
static int group_bad;                  /* failures inside the current aggregate group */
static int last_group_bad;             /* result of the group that ended last */
static void chk(const char *name, int ok)
{
	printk("AXV-TEST %s uvm.%s\n", ok ? "PASS" : "FAIL", name);
	if (!ok) { fails++; group_bad++; }
}
static void group_end(const char *agg)
{
	printk("AXV-TEST %s uvm.%s\n", group_bad ? "FAIL" : "PASS", agg);
	if (group_bad) fails++;
	last_group_bad = group_bad;
	group_bad = 0;
}

/* ---- ring-3 program: position fixed by the VAs above. Reports through SYS_REPORT:
 *   rdi data[0], rsi huge[0], r10 brk[0], r8 mmap[0], r9 stack[0xff8], rbx shared[0], rdx = CS, all read BEFORE its own writes.
 * Then it writes its tag (data[8], set by the kernel) into [0] of data, huge, brk, mmap, shared and pushes it on the stack. ---- */
__asm__(
	".pushsection .rodata\n"
	".global ax_fc_start\n.global ax_fc_end\n"
	"ax_fc_start:\n"
	"	movq 0x401008, %rcx\n"
	"	movq 0x401000, %rdi\n"
	"	movq 0x600000, %rsi\n"
	"	movq 0x403000, %r10\n"
	"	movq 0x404000, %r8\n"
	"	movq 0x402ff8, %r9\n"
	"	movq 0x405000, %rbx\n"
	"	movq %rcx, 0x401000\n"
	"	movq %rcx, 0x600000\n"
	"	movq %rcx, 0x403000\n"
	"	movq %rcx, 0x404000\n"
	"	movq %rcx, 0x405000\n"
	"	pushq %rcx\n"
	"	movq %cs, %rdx\n"
	"	movl $0x4f4, %eax\n"
	"	syscall\n"
	"	ud2\n"
	"ax_fc_end:\n"
	".popsection\n");
extern const uint8_t ax_fc_start[], ax_fc_end[];

struct report { uint64_t cs, data, huge, brk, mmap, stack, shared; int seen; };
static struct report rep;
static void *jb[5];
static uint8_t kstack[16384] __attribute__((aligned(16)));

static ax_sysret_t hook(ax_syscall_frame_t *f)
{
	if (f->nr == SYS_REPORT) {
		rep.cs = f->arg[2]; rep.data = f->arg[0]; rep.huge = f->arg[1]; rep.brk = f->arg[3];
		rep.mmap = f->arg[4]; rep.stack = f->arg[5]; rep.shared = f->rbx; rep.seen = 1;
		ax_aspace_switch(ax_aspace_kernel());      /* back to the kernel space before touching test state */
		__builtin_longjmp(jb, 1);
	}
	return -38;
}

/* Run the program in `as` until it reports. Returns with the kernel space loaded. */
static __attribute__((noinline)) void run_ring3(struct ax_aspace *as)
{
	rep.seen = 0;
	if (__builtin_setjmp(jb) == 0) {
		ax_aspace_switch(as);
		ax_enter_user(TEXT_VA, STACK_VA + PG);
	}
}

/* ---- helpers ---- */
static uint8_t *alias(struct ax_aspace *as, uint64_t va)
{
	uint64_t ph;
	if (ax_translate(as, va, &ph, NULL) != 0) return 0;
	return ax_phys_to_virt(ph);
}
static uint64_t free_total(void)
{
	struct ax_pmm_stats st; uint64_t t = 0;
	ax_pmm_get_stats(&st);
	for (int i = 0; i < AX_ZONE_COUNT; i++) t += st.free_pages[i];
	return t;
}
static void fill(uint8_t *p, size_t n, uint8_t seed)
{
	for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 131u + seed * 17u + (i >> 8));
}
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void wr64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

static void *wk_p2v(uint64_t phys, void *ctx) { (void)ctx; return ax_phys_to_virt(phys); }
static int wk_alloc(uint64_t *phys, void *ctx) { (void)ctx; uint64_t p = ax_page_alloc(0, 0); if (!p) return AX_WERR_NOMEM; *phys = p; return 0; }
static const struct ax_walk_ops WOPS = { .phys_to_virt = wk_p2v, .alloc_table = wk_alloc, .ctx = 0 };
static int raw(struct ax_aspace *as, uint64_t va, struct ax_walk_result *r)
{ return ax_walk_lookup(&WOPS, ax_aspace_root_phys(as), va, r); }

struct pgdesc { const char *name; uint64_t va; size_t len; uint32_t flags; int owned; int level; };
static const struct pgdesc PGS[] = {
	{ "text",   TEXT_VA,   PG,       AX_MAP_USER | AX_MAP_EXEC,  1, 1 },
	{ "data",   DATA_VA,   PG,       AX_MAP_USER | AX_MAP_WRITE, 1, 1 },
	{ "stack",  STACK_VA,  PG,       AX_MAP_USER | AX_MAP_WRITE, 1, 1 },
	{ "brk",    BRK_VA,    PG,       AX_MAP_USER | AX_MAP_WRITE, 1, 1 },
	{ "mmap",   MMAP_VA,   PG,       AX_MAP_USER | AX_MAP_WRITE, 1, 1 },
	{ "shared", SHARED_VA, PG,       AX_MAP_USER | AX_MAP_WRITE, 0, 1 },
	{ "huge",   HUGE_VA,   HUGE_LEN, AX_MAP_USER | AX_MAP_WRITE, 1, 2 },
};
#define NPG (sizeof PGS / sizeof PGS[0])

/* Build a parent. have_huge: add the 2 MiB leaf. *shared_frame receives the kernel frame behind the non-owned page. */
static struct ax_aspace *build_parent(int have_huge, uint64_t *shared_frame)
{
	struct ax_aspace *p = ax_aspace_new();
	if (!p) return 0;
	int rc = 0;
	for (unsigned i = 0; i < NPG; i++) {
		const struct pgdesc *d = &PGS[i];
		if (d->level == 2) continue;
		if (d->owned) rc |= ax_map_alloc(p, d->va, d->len, d->flags);
	}
	*shared_frame = ax_page_alloc(0, AX_ALLOC_ZERO);
	if (!*shared_frame || rc) return 0;
	if (ax_map(p, SHARED_VA, *shared_frame, PG, AX_MAP_USER | AX_MAP_WRITE)) return 0;
	if (have_huge) {
		uint64_t f = ax_page_alloc(9, AX_ALLOC_ZERO);
		if (!f) return p;                            /* caller notices: no huge leaf */
		if (ax_walk_map(&WOPS, ax_aspace_root_phys(p), HUGE_VA, f,
				AX_PTE_W | AX_PTE_U | AX_PTE_NX | AX_PTE_OWNED, 2, 0) != 0) { ax_page_free(f, 9); return p; }
	}
	/* contents through the HHDM alias: pattern per page; the program text goes at the start of the text page */
	for (unsigned i = 0; i < NPG; i++) {
		const struct pgdesc *d = &PGS[i];
		uint8_t *a = alias(p, d->va);
		if (a) fill(a, d->len, (uint8_t)(i + 1));
	}
	memcpy(alias(p, TEXT_VA), ax_fc_start, (size_t)(ax_fc_end - ax_fc_start));
	return p;
}

static int pages_equal_content(struct ax_aspace *a, struct ax_aspace *b, const struct pgdesc *d)
{
	uint8_t *x = alias(a, d->va), *y = alias(b, d->va);
	return x && y && memcmp(x, y, d->len) == 0;
}

static int run_main_test(void)
{
	uint64_t shared_frame = 0;
	struct ax_aspace *K = ax_aspace_kernel();

	/* warm the allocators once so the baseline below is exact (heap slabs, first-use tables) */
	{
		uint64_t sf0;
		struct ax_aspace *w = build_parent(0, &sf0);
		struct ax_aspace *wc = w ? ax_aspace_clone(w) : 0;
		if (wc) ax_aspace_destroy(wc);
		if (w) ax_aspace_destroy(w);
		if (sf0) ax_page_free(sf0, 0);
	}
	uint64_t f_base = free_total();

	struct ax_aspace *P = build_parent(1, &shared_frame);
	if (!P) { chk("parent_built", 0); return 1; }
	struct ax_walk_result rp, rc_;
	int have_huge = raw(P, HUGE_VA, &rp) == 0 && rp.level == 2;
	chk("parent_has_2m_leaf", have_huge);
	if (!have_huge) printk("AXV-TEST SKIP uvm.fork_clone_huge (no free 2 MiB block)\n");
	uint64_t f_parent = free_total();

	struct ax_aspace *C = ax_aspace_clone(P);
	chk("clone_returns_new_space", C && C != P && ax_aspace_root_phys(C) != ax_aspace_root_phys(P));
	if (!C) return 1;
	uint64_t f_clone = free_total();
	chk("clone_consumed_frames", f_clone < f_parent);

	/* --- structure: frames, flags, bytes --- */
	group_bad = 0;
	for (unsigned i = 0; i < NPG; i++) {
		const struct pgdesc *d = &PGS[i];
		if (d->level == 2 && !have_huge) continue;
		uint64_t pa = 0, pc = 0; uint32_t fa = 0, fc = 0;
		int ta = ax_translate(P, d->va, &pa, &fa), tc = ax_translate(C, d->va, &pc, &fc);
		char n[48];
		/* names: build "<page>_<what>" by hand (no snprintf in the kernel) */
		const char *w[5] = { "mapped_in_child", d->owned ? "frame_differs" : "frame_shared", "flags_equal", "bytes_equal", "pte_ok" };
		int ok[5];
		ok[0] = ta == 0 && tc == 0;
		ok[1] = ok[0] && (d->owned ? pa != pc : pa == pc);
		ok[2] = ok[0] && fa == fc && fa == d->flags;
		ok[3] = pages_equal_content(P, C, d);
		int pte = raw(P, d->va, &rp) == 0 && raw(C, d->va, &rc_) == 0 && rp.level == d->level && rc_.level == d->level &&
			  rp.flags == rc_.flags && ((rc_.flags & AX_PTE_OWNED) != 0) == d->owned && (rc_.flags & AX_PTE_P);
		if (d->flags & AX_MAP_EXEC) pte = pte && !(rc_.flags & AX_PTE_NX) && !(rc_.flags & AX_PTE_W);
		else pte = pte && (rc_.flags & AX_PTE_NX);
		if (d->flags & AX_MAP_WRITE) pte = pte && (rc_.flags & AX_PTE_W);
		ok[4] = pte;
		for (int k = 0; k < 5; k++) {
			unsigned m = 0; const char *s = d->name; while (*s && m < 20) n[m++] = *s++;
			n[m++] = '_'; s = w[k]; while (*s && m < 46) n[m++] = *s++; n[m] = 0;
			chk(n, ok[k]);
		}
	}
	{
		uint64_t *ra = ax_phys_to_virt(ax_aspace_root_phys(P)), *rcc = ax_phys_to_virt(ax_aspace_root_phys(C));
		int same = 1; for (int i = 256; i < 512; i++) same &= ra[i] == rcc[i];
		chk("kernel_half_shared", same);
	}
	/* text must not be writable and executable-only; data must not be executable (translate flags, independent of the PTE walker) */
	{
		uint32_t ft = 0, fd = 0;
		uint64_t ph_;
		ax_translate(C, TEXT_VA, &ph_, &ft); ax_translate(C, DATA_VA, &ph_, &fd);
		chk("child_text_not_writable_and_exec", !(ft & AX_MAP_WRITE) && (ft & AX_MAP_EXEC));
		chk("child_data_writable_and_nx", (fd & AX_MAP_WRITE) && !(fd & AX_MAP_EXEC));
	}
	group_end("fork_clone_structure");
	if (last_group_bad) {   /* never run a ring-3 program on a clone that is already known to be wrong (garbage text would hang the VM) */
		printk("AXV-TEST FAIL uvm.fork_clone_independent (not run: structure checks failed)\n");
		fails++;
		goto after_ring3;
	}

	/* --- independence through a real ring-3 program --- */
	group_bad = 0;
	static uint8_t snap_p[NPG][64];          /* first 64 bytes of every page of the parent, to see what changed */
	for (unsigned i = 0; i < NPG; i++) {
		if (PGS[i].level == 2 && !have_huge) continue;
		memcpy(snap_p[i], alias(P, PGS[i].va), 64);
	}
	const uint64_t orig_data = rd64(alias(P, DATA_VA)), orig_huge = have_huge ? rd64(alias(P, HUGE_VA)) : 0,
		orig_brk = rd64(alias(P, BRK_VA)), orig_mmap = rd64(alias(P, MMAP_VA)),
		orig_stack = rd64(alias(P, STACK_VA) + 0xff8), orig_shared = rd64(alias(P, SHARED_VA));
	const uint64_t TAG_C = 0xC1C1C1C1AAAA0001ull, TAG_P = 0x9E9E9E9E55550002ull;

	wr64(alias(C, DATA_VA) + 8, TAG_C);                  /* tag for the child run lives in the CHILD's data page */
	uint64_t parent_tag_slot = rd64(alias(P, DATA_VA) + 8);   /* parent's data[8] stays as it was */
	run_ring3(C);
	chk("ring3_child_reported", rep.seen == 1 && rep.cs == 0x23);
	chk("ring3_child_saw_parents_data_at_clone_time", rep.data == orig_data && rep.huge == orig_huge && rep.brk == orig_brk &&
	    rep.mmap == orig_mmap && rep.stack == orig_stack && rep.shared == orig_shared);
	chk("ring3_child_wrote_its_own_pages", rd64(alias(C, DATA_VA)) == TAG_C && rd64(alias(C, BRK_VA)) == TAG_C &&
	    rd64(alias(C, MMAP_VA)) == TAG_C && rd64(alias(C, STACK_VA) + 0xff8) == TAG_C && (!have_huge || rd64(alias(C, HUGE_VA)) == TAG_C));
	int par_same = 1;
	for (unsigned i = 0; i < NPG; i++) {
		if (!PGS[i].owned || (PGS[i].level == 2 && !have_huge)) continue;
		uint8_t now[64]; memcpy(now, alias(P, PGS[i].va), 64);
		if (memcmp(now, snap_p[i], 64) != 0) par_same = 0;
	}
	chk("parent_pages_unchanged_after_child_ran", par_same && rd64(alias(P, DATA_VA) + 8) == parent_tag_slot);
	chk("shared_page_visible_in_both", rd64(alias(P, SHARED_VA)) == TAG_C && rd64(alias(C, SHARED_VA)) == TAG_C);

	wr64(alias(P, DATA_VA) + 8, TAG_P);
	uint64_t child_keep[NPG];
	for (unsigned i = 0; i < NPG; i++) child_keep[i] = (PGS[i].level == 2 && !have_huge) ? 0 : rd64(alias(C, PGS[i].va));
	run_ring3(P);
	chk("ring3_parent_reported", rep.seen == 1 && rep.cs == 0x23);
	chk("ring3_parent_wrote_its_own_pages", rd64(alias(P, DATA_VA)) == TAG_P && rd64(alias(P, BRK_VA)) == TAG_P &&
	    rd64(alias(P, MMAP_VA)) == TAG_P && rd64(alias(P, STACK_VA) + 0xff8) == TAG_P && (!have_huge || rd64(alias(P, HUGE_VA)) == TAG_P));
	int chd_same = 1;
	for (unsigned i = 0; i < NPG; i++) {
		if (!PGS[i].owned || (PGS[i].level == 2 && !have_huge)) continue;
		if (rd64(alias(C, PGS[i].va)) != child_keep[i]) chd_same = 0;
	}
	chk("child_pages_unchanged_after_parent_ran", chd_same && rd64(alias(C, DATA_VA)) == TAG_C);
	chk("distinct_tags_in_distinct_frames", rd64(alias(P, DATA_VA)) != rd64(alias(C, DATA_VA)));
	chk("ring3_text_untouched_in_both", memcmp(alias(P, TEXT_VA), alias(C, TEXT_VA), 4096) == 0);
	chk("kernel_space_active_again", ax_aspace_current() == K);
	group_end("fork_clone_independent");

after_ring3:
	/* --- destroy accounting --- */
	group_bad = 0;
	chk("not_active_before_destroy", ax_aspace_current() != C && ax_aspace_current() != P);
	ax_aspace_destroy(C);
	chk("child_destroy_returns_to_parent_state", free_total() == f_parent);
	ax_aspace_destroy(P);
	ax_page_free(shared_frame, 0);
	chk("parent_destroy_returns_to_baseline", free_total() == f_base);
	chk("no_bad_frees", ax_pmm_bad_frees() == 0);
	group_end("fork_clone_destroy");
	(void)f_clone;
	return 0;
}


#ifdef FC_HAVE_UVM
/* ax_uvm_fork on a cloned space: the bookkeeping is copied, and brk/mmap/munmap in the child never touch the parent. */
static void uvm_fork_test(void)
{
	group_bad = 0;
	struct ax_aspace *P = ax_aspace_new();
	struct ax_uvm_state ps, cs;
	if (!P) { chk("uvm_parent_built", 0); group_end("fork_uvm_state"); return; }
	{ struct ax_aspace *w = ax_aspace_clone(P); if (w) ax_aspace_destroy(w); }   /* warm */
	uint64_t f0 = free_total();
	ax_uvm_init(&ps, 0x410000ull);
	uint64_t brk0 = ax_uvm_brk(&ps, P, 0x410000ull + 2 * PG + 100);
	chk("uvm_parent_brk_grown", brk0 == 0x410000ull + 2 * PG + 100);
	int64_t pm = ax_uvm_mmap(&ps, P, 0, 3 * PG, AX_PROT_READ | AX_PROT_WRITE, AX_MAP_PRIVATE | AX_MAP_ANONYMOUS);
	chk("uvm_parent_mmap_ok", pm > 0 && !AX_IS_ERR(pm));
	if (pm <= 0) { ax_aspace_destroy(P); group_end("fork_uvm_state"); return; }
	fill(alias(P, 0x410000ull), PG, 41); fill(alias(P, 0x411000ull), PG, 42);
	for (int i = 0; i < 3; i++) fill(alias(P, (uint64_t)pm + i * PG), PG, (uint8_t)(50 + i));
	uint8_t keep_brk[PG], keep_mm[PG];
	memcpy(keep_brk, alias(P, 0x410000ull), PG); memcpy(keep_mm, alias(P, (uint64_t)pm), PG);

	struct ax_aspace *C = ax_aspace_clone(P);
	chk("uvm_clone_ok", C != 0);
	if (!C) { ax_aspace_destroy(P); group_end("fork_uvm_state"); return; }
	ax_uvm_fork(&cs, &ps);
	int same = cs.brk_start == ps.brk_start && cs.brk_cur == ps.brk_cur && cs.mmap_cursor == ps.mmap_cursor && cs.nregions == ps.nregions;
	for (uint32_t i = 0; same && i < ps.nregions; i++)
		same = cs.regions[i].start == ps.regions[i].start && cs.regions[i].len == ps.regions[i].len && cs.regions[i].prot == ps.regions[i].prot;
	chk("uvm_fork_state_copied", same);
	chk("uvm_child_sees_parent_bytes", memcmp(alias(C, 0x410000ull), keep_brk, PG) == 0 && memcmp(alias(C, (uint64_t)pm), keep_mm, PG) == 0);

	/* child grows brk and maps a new region: the parent must not see either */
	uint64_t cb = ax_uvm_brk(&cs, C, 0x410000ull + 4 * PG);
	int64_t cm = ax_uvm_mmap(&cs, C, 0, 2 * PG, AX_PROT_READ | AX_PROT_WRITE, AX_MAP_PRIVATE | AX_MAP_ANONYMOUS);
	uint64_t dummy;
	chk("uvm_child_brk_grew", cb == 0x410000ull + 4 * PG && ax_translate(C, 0x413000ull, &dummy, 0) == 0);
	chk("uvm_parent_brk_unchanged", ps.brk_cur == brk0 && ax_translate(P, 0x413000ull, &dummy, 0) == -2);
	chk("uvm_child_mmap_new_region", cm > 0 && !AX_IS_ERR(cm) && ax_translate(C, (uint64_t)cm, &dummy, 0) == 0);
	chk("uvm_parent_state_unchanged_by_child_mmap", ps.nregions == 1 && ps.mmap_cursor != cs.mmap_cursor && ax_translate(P, (uint64_t)cm, &dummy, 0) == -2);

	/* the parent maps next: it gets the SAME virtual address the child's new region got (same cursor) in a different frame */
	int64_t pm2 = ax_uvm_mmap(&ps, P, 0, 2 * PG, AX_PROT_READ | AX_PROT_WRITE, AX_MAP_PRIVATE | AX_MAP_ANONYMOUS);
	uint64_t pa = 0, pc = 0;
	chk("uvm_same_va_different_frames", pm2 == cm && ax_translate(P, (uint64_t)pm2, &pa, 0) == 0 && ax_translate(C, (uint64_t)cm, &pc, 0) == 0 && pa != pc);
	wr64(alias(P, (uint64_t)pm2), 0x1111111111111111ull); wr64(alias(C, (uint64_t)cm), 0x2222222222222222ull);
	chk("uvm_writes_stay_separate", rd64(alias(P, (uint64_t)pm2)) == 0x1111111111111111ull && rd64(alias(C, (uint64_t)cm)) == 0x2222222222222222ull);

	/* child unmaps the inherited region: the parent's copy survives with its bytes */
	uint64_t fc = free_total();
	int64_t um = ax_uvm_munmap(&cs, C, (uint64_t)pm, 3 * PG);
	chk("uvm_child_munmap_inherited_ok", um == 0 && ax_translate(C, (uint64_t)pm, &dummy, 0) == -2);
	chk("uvm_child_munmap_freed_its_frames", free_total() == fc + 3);
	chk("uvm_parent_region_intact_after_child_munmap", ax_translate(P, (uint64_t)pm, &dummy, 0) == 0 && memcmp(alias(P, (uint64_t)pm), keep_mm, PG) == 0 &&
	    memcmp(alias(P, 0x410000ull), keep_brk, PG) == 0);

	/* child shrinks brk back: parent's brk pages stay */
	uint64_t sb = ax_uvm_brk(&cs, C, 0x410000ull);
	chk("uvm_child_brk_shrink_parent_intact", sb == 0x410000ull && ax_translate(C, 0x410000ull, &dummy, 0) == -2 &&
	    ax_translate(P, 0x410000ull, &dummy, 0) == 0 && memcmp(alias(P, 0x410000ull), keep_brk, PG) == 0);

	ax_aspace_destroy(C);
	ax_aspace_destroy(P);
	chk("uvm_destroy_both_returns_to_baseline", free_total() == f0 + 1 /* f0 was taken with the parent root already allocated */);
	chk("uvm_no_bad_frees", ax_pmm_bad_frees() == 0);
	group_end("fork_uvm_state");
}
#endif

/* ---- real out-of-memory sweep ---- */
#define MAXK 96
static int oom_result[MAXK + 1];          /* 1 = clone failed cleanly, 2 = succeeded and destroyed cleanly, 0 = BUG */

static void oom_sweep(int have_huge_parent, const char *tag_ok, const char *tag_parent)
{
	uint64_t sf = 0;
	struct ax_aspace *P = build_parent(have_huge_parent, &sf);
	if (!P) { chk(tag_parent, 0); return; }
	int has2m = have_huge_parent;
	struct ax_walk_result r;
	if (has2m && !(raw(P, HUGE_VA, &r) == 0 && r.level == 2)) has2m = 0;
	uint64_t snap_phys[NPG]; uint32_t snap_fl[NPG]; uint64_t sum_before = 0;
	for (unsigned i = 0; i < NPG; i++) {
		snap_phys[i] = 0; snap_fl[i] = 0;
		if (PGS[i].level == 2 && !has2m) continue;
		ax_translate(P, PGS[i].va, &snap_phys[i], &snap_fl[i]);
		const uint8_t *a = alias(P, PGS[i].va); size_t n = PGS[i].len > 4096 ? 4096 : PGS[i].len;
		for (size_t k = 0; k < n; k++) sum_before = sum_before * 31 + a[k];
	}
	uint64_t f_before = free_total();
	/* drain: pages linked through their first qword (no memory needed to track them) */
	uint64_t head = 0, p;
	unsigned drained = 0;
	while ((p = ax_page_alloc(0, 0)) != 0) { *(uint64_t *)ax_phys_to_virt(p) = head; head = p; drained++; }
	int first_success = -1, bug = 0;
	for (int k = 0; k <= MAXK; k++) oom_result[k] = -1;
	for (int k = 0; k <= MAXK; k++) {
		/* free exactly one more frame (K == given) */
		if (k > 0 && head) { uint64_t n = *(uint64_t *)ax_phys_to_virt(head); ax_page_free(head, 0); head = n; }
		uint64_t f0 = free_total();
		struct ax_aspace *c = ax_aspace_clone(P);
		if (!c) {
			oom_result[k] = free_total() == f0 ? 1 : 0;
		} else {
			ax_aspace_destroy(c);
			oom_result[k] = free_total() == f0 ? 2 : 0;
			if (first_success < 0) first_success = k;
		}
		if (!oom_result[k]) bug++;
		if (c) break;               /* success: the sweep is over (a 2 MiB parent is expected never to get here) */
	}
	/* give everything back */
	while (head) { uint64_t n = *(uint64_t *)ax_phys_to_virt(head); ax_page_free(head, 0); head = n; }
	/* parent untouched? */
	int intact = 1; uint64_t sum_after = 0;
	for (unsigned i = 0; i < NPG; i++) {
		if (PGS[i].level == 2 && !has2m) continue;
		uint64_t ph = 0; uint32_t fl = 0;
		if (ax_translate(P, PGS[i].va, &ph, &fl) || ph != snap_phys[i] || fl != snap_fl[i]) intact = 0;
		const uint8_t *a = alias(P, PGS[i].va); size_t n = PGS[i].len > 4096 ? 4096 : PGS[i].len;
		for (size_t k = 0; k < n; k++) sum_after = sum_after * 31 + a[k];
	}
	int nfail = 0; for (int k = 0; k <= MAXK; k++) if (oom_result[k] == 1) nfail++;
	printk("AXV-TEST note: oom sweep (2m_parent=%d): drained=%u failed_clones=%d first_success_at_K=%d free_before=%lu\n",
	       has2m, drained, nfail, first_success, (unsigned long)f_before);
	chk(tag_parent, intact && sum_before == sum_after && free_total() == f_before);
	if (has2m) chk(tag_ok, bug == 0 && nfail > 0 && first_success < 0);
	else chk(tag_ok, bug == 0 && nfail > 0 && first_success > 0);
	ax_aspace_destroy(P);
	if (sf) ax_page_free(sf, 0);
}

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (fork-clone selftest build)\n");
	arch_init();
	outb(0x21, 0xff); outb(0xa1, 0xff);                /* no legacy PIC interrupt can arrive while ring 3 runs */
	printk("AXV-TEST BEGIN uvm_fork_clone\n");
	ax_usermode_set_dispatch_hook(hook);
	ax_usermode_init((uint64_t)(uintptr_t)(kstack + sizeof kstack));
	uint64_t f_all0 = free_total();
	run_main_test();
	uint64_t f_all = free_total();
	printk("AXV-TEST note: free frames before test %lu, after main test %lu\n", (unsigned long)f_all0, (unsigned long)f_all);
	group_bad = 0;
#ifdef FC_HAVE_UVM
	uvm_fork_test();
#endif
	group_bad = 0;
	oom_sweep(0, "oom_clone_fails_cleanly_then_succeeds", "oom_parent_untouched");
	oom_sweep(1, "oom_2m_clone_fails_cleanly", "oom_2m_parent_untouched");
	group_end("fork_clone_oom");
	printk("AXV-TEST note: free frames at end %lu\n", (unsigned long)free_total());
	chk("memory_back_to_start", free_total() == f_all);
	printk("AXV-TEST END uvm_fork_clone fails=%d\n", fails);
	qemu_exit(fails == 0);
}
#endif /* AX_FORK_CLONE_SELFTEST */
