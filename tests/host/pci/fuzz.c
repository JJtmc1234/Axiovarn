/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/drivers/pci/pci_access.c kernel/drivers/pci/pci_ecam.c kernel/drivers/pci/pci_mcfg.c kernel/drivers/pci/pci_init.c kernel/drivers/pci/pci_legacy.c kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_cap.c */
/* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
/*
 * MOCK: bounded fuzzer for the kernel/drivers/pci sources (T022, L01-W10).
 * Everything here runs on a hostile in-memory config-space model, NOT real hardware.
 *
 * Limits: fixed iteration count, 1 MiB output cap, 60 s wall clock (alarm), per-iteration
 * config-access budget (an infinite loop in a parser shows up as a budget overrun, reported
 * as HANG with its seed). Build with -fsanitize=address,undefined.
 * Replay one case:  ./fuzz --seed <seed> --iters 1 -v
 * Scratch (if any) goes under ~/.cache/axiovarn/host-tests/, never /tmp.
 *
 * Exercises (contract in ax/pci.h): ax_pci_set_ops, ax_pci_enumerate,
 * ax_pci_probe_bars, ax_pci_find_cap, ax_pci_find_ext_cap, ax_pci_msix_info,
 * ax_pci_next_vendor_cap. MCFG fuzzing needs W03's final entry point: see fuzz_mcfg TODO.
 */
#include <ax/pci.h>
#include <ax/boot.h>
#include <ax/types.h>
#include "../../../kernel/drivers/pci/pci_ecam.h"
#include "fakebus.h"
#include "fakebus_ports.h"
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/prctl.h>
#include <unistd.h>

#if defined(__has_include)
# if __has_include(<sanitizer/common_interface_defs.h>)
#  include <sanitizer/common_interface_defs.h>
#  define HAVE_SAN 1
# endif
#endif

/* Core-dump safety (Archie, 2026-11-28): execve resets dumpable to 1, so the binary itself clears it as its very first
 * action, before main and before any sanitizer report. Failures are reported by exit code, never by a crash. */
__attribute__((constructor(101))) static void axfz_no_coredump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

#define OUT_CAP     (1u << 20)
#define MAX_FUNCS   512
#define CFG_SIZE    4096
#define ACCESS_BUDGET 2000000u
#define WALL_SECONDS 60
static unsigned wall_seconds = WALL_SECONDS;
static unsigned maxfail = 20;
static int waive_f1, waive_f3;   /* --waive f1,f3 / AX_FUZZ_WAIVE=f1,f3: skip those oracles for a baseline while a KNOWN bug is open. Both are fixed now; nothing is waived by default. */
static const char *inject;   /* "", hang, spin, oob, badop: deliberate faults to prove the detectors work */

/* ---- output with a hard cap ---- */
static size_t out_bytes;
static int verbose;
static void say(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if ((size_t)n >= sizeof buf) n = sizeof buf - 1;
	if (out_bytes + (size_t)n > OUT_CAP) return;
	out_bytes += (size_t)n;
	fwrite(buf, 1, (size_t)n, stdout);
}

/* The kernel parsers call printk; swallow it (counted against the cap) unless -v. */
__attribute__((weak)) int printk(const char *fmt, ...)
{
	if (!verbose) return 0;
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (n > 0) say("  k: %s", buf);
	return n;
}

/* ---- PRNG (xorshift64*, seed fully determines a case) ---- */
static u64 rng_state;
static u64 rnd(void)
{
	u64 x = rng_state;
	x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
	rng_state = x;
	return x * 0x2545F4914F6CDD1DULL;
}
static u32 rn(u32 n) { return n ? (u32)(rnd() % n) : 0; }
static void seed_rng(u64 s) { rng_state = s ? s : 0x9E3779B97F4A7C15ULL; rnd(); }

/* ---- hostile config-space bus ---- */
struct fn { u8 bus, dev, fn; u8 used; u8 cfg[CFG_SIZE]; };
static int legacy_case;   /* this case models the 256-byte legacy view */
static int in_ext;        /* inside ax_pci_find_ext_cap: probing >= 0x100 is legitimate there */
static struct fn funcs[MAX_FUNCS];
static int nfuncs;
static u64 cur_seed;
static unsigned cur_scn;
static u32 accesses;
static jmp_buf hang_jmp;
static int in_case;
static u32 oob_reports;
static unsigned long st_cases_with_devs, st_devs, st_caps, st_bridges, st_max_devs, st_accesses;
static const char *oob_what;

static struct fn *find_fn(struct ax_pci_addr a)
{
	if (a.seg) return NULL;
	for (int i = 0; i < nfuncs; i++)
		if (funcs[i].bus == a.bus && funcs[i].dev == a.dev && funcs[i].fn == a.fn)
			return &funcs[i];
	return NULL;
}

static struct fn *add_fn(u8 bus, u8 dev, u8 fnn)
{
	for (int i = 0; i < nfuncs; i++)
		if (funcs[i].bus == bus && funcs[i].dev == dev && funcs[i].fn == fnn)
			return &funcs[i];
	if (nfuncs >= MAX_FUNCS) return NULL;
	struct fn *f = &funcs[nfuncs++];
	memset(f, 0, sizeof *f);
	f->bus = bus; f->dev = dev; f->fn = fnn; f->used = 1;
	return f;
}

/* Legacy view reaches 0..255 only. Parsers other than the extended-cap lookup must not ask for more. */
static int legacy_oob(u16 off, u8 width, const char *op)
{
	if (!legacy_case || (unsigned)off + width <= 256) return 0;
	if (!in_ext) {
		oob_reports++; oob_what = "access above 0xFF over legacy view outside ext-cap lookup";
		say("BUG %s off=0x%x width=%u over 256-byte legacy view seed=%llu scn=%u\n", op, off, width,
		    (unsigned long long)cur_seed, cur_scn);
	}
	return 1;                                   /* the backend refuses: reads all-ones, writes dropped */
}

static void budget_tick(void)
{
	if (in_case && ++accesses > ACCESS_BUDGET) longjmp(hang_jmp, 1);
}

static u32 own_read(void *ctx, struct ax_pci_addr a, u16 off, u8 width)
{
	(void)ctx;
	budget_tick();
	if ((width != 1 && width != 2 && width != 4) || (unsigned)off + width > CFG_SIZE ||
	    (off & (width - 1))) {
		oob_reports++; oob_what = "read: bad width/offset/alignment";
		say("BUG read off=0x%x width=%u (out of range or misaligned) seed=%llu scn=%u\n",
		    off, width, (unsigned long long)cur_seed, cur_scn);
		return ~0u >> (32 - 8 * (width & 3 ? width : 4)) ;
	}
	if (legacy_oob(off, width, "read")) return width == 4 ? 0xFFFFFFFFu : width == 2 ? 0xFFFFu : 0xFFu;
	struct fn *f = find_fn(a);
	if (!f) return width == 4 ? 0xFFFFFFFFu : width == 2 ? 0xFFFFu : 0xFFu;
	u32 v = 0;
	memcpy(&v, &f->cfg[off], width);
	return v;
}

static void own_write(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val)
{
	(void)ctx;
	budget_tick();
	if ((width != 1 && width != 2 && width != 4) || (unsigned)off + width > CFG_SIZE ||
	    (off & (width - 1))) {
		oob_reports++; oob_what = "write: bad width/offset/alignment";
		say("BUG write off=0x%x width=%u (out of range or misaligned) seed=%llu scn=%u\n",
		    off, width, (unsigned long long)cur_seed, cur_scn);
		return;
	}
	if (legacy_oob(off, width, "write")) return;
	struct fn *f = find_fn(a);
	if (!f) return;
	memcpy(&f->cfg[off], &val, width);   /* hostile: stores everything, so BAR sizing sees all-ones back */
}

static const struct ax_pci_ops own_ops = { own_read, own_write, NULL };

/* Wrapper used for fakebus-backed cases: same budget and contract checks, forwards to the inner ops. */
static struct ax_pci_ops inner;
static u32 wr_read(void *ctx, struct ax_pci_addr a, u16 off, u8 width)
{
	(void)ctx;
	budget_tick();
	if ((width != 1 && width != 2 && width != 4) || (unsigned)off + width > CFG_SIZE || (off & (width - 1))) {
		oob_reports++; oob_what = "fakebus read: bad width/offset/alignment";
		say("BUG fakebus read off=0x%x width=%u seed=%llu scn=%u\n", off, width, (unsigned long long)cur_seed, cur_scn);
		return ~0u;
	}
	(void)legacy_oob(off, width, "fakebus read");
	return inner.read(inner.ctx, a, off, width);
}
static void wr_write(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val)
{
	(void)ctx;
	budget_tick();
	if ((width != 1 && width != 2 && width != 4) || (unsigned)off + width > CFG_SIZE || (off & (width - 1))) {
		oob_reports++; oob_what = "fakebus write: bad width/offset/alignment";
		say("BUG fakebus write off=0x%x width=%u seed=%llu scn=%u\n", off, width, (unsigned long long)cur_seed, cur_scn);
		return;
	}
	(void)legacy_oob(off, width, "fakebus write");
	inner.write(inner.ctx, a, off, width, val);
}
static const struct ax_pci_ops wr_ops = { wr_read, wr_write, NULL };
static const struct ax_pci_ops *active_ops = &own_ops;
static struct fakebus *cur_fb;
static int cur_fb_legacy;   /* legacy view: offsets >= 256 are expected to be refused, not a parser bug */

/* ---- config-space builders ---- */
static void put8(struct fn *f, u16 o, u8 v)  { f->cfg[o] = v; }
static void put16(struct fn *f, u16 o, u16 v) { memcpy(&f->cfg[o], &v, 2); }
static void put32(struct fn *f, u16 o, u32 v) { memcpy(&f->cfg[o], &v, 4); }

static void fill_ids(struct fn *f, u8 hdr)
{
	put16(f, 0x00, (u16)(0x1000 + rn(0xEFFF)));
	put16(f, 0x02, (u16)rn(0x10000));
	put8(f, 0x0E, hdr);
	put32(f, 0x08, rn(0xFFFFFFFFu));
}

static void garbage_bars(struct fn *f, int n)
{
	for (int i = 0; i < n; i++) put32(f, (u16)(0x10 + 4 * i), (u32)rnd());
}

static void junk_all(struct fn *f)
{
	for (int i = 0; i < CFG_SIZE; i += 8) { u64 r = rnd(); memcpy(&f->cfg[i], &r, 8); }
}

static void bridge_numbers(struct fn *f, u8 pri, u8 sec, u8 sub)
{
	put8(f, 0x18, pri); put8(f, 0x19, sec); put8(f, 0x1A, sub);
}

/* cap chain: status bit4, pointer at 0x34 (type 0/1). mode picks the hostility. */
static void cap_chain(struct fn *f, int hostile)
{
	put16(f, 0x06, (u16)(rn(2) ? 0x0010 : (u16)rnd()));
	switch (rn(hostile ? 7 : 1)) {
	case 6: { /* maximal chain: every dword slot 0x40..0xFC, last one links back to 0x40 or ends */
		for (u16 o = 0x40; o <= 0xFC; o += 4) {
			put8(f, o, (u8)rn(0x20)); put8(f, o + 1, (u8)(o == 0xFC ? (rn(2) ? 0x40 : 0) : o + 4));
		}
		put8(f, 0x34, 0x40);
		break; }
	case 0: { /* sane short chain */
		u8 p = 0x40;
		for (int i = 0; i < 4; i++) {
			put8(f, p, (u8)rn(0x20)); put8(f, p + 1, i == 3 ? 0 : (u8)(p + 8));
			p += 8;
		}
		put8(f, 0x34, 0x40);
		break; }
	case 1: put8(f, 0x34, 0x40); put8(f, 0x40, 0x09); put8(f, 0x41, 0x40); break;          /* self loop */
	case 2: put8(f, 0x34, 0x40); put8(f, 0x41, 0x50); put8(f, 0x51, 0x40); break;          /* 2-cycle */
	case 3: put8(f, 0x34, (u8)(0xF0 + rn(16))); put8(f, 0xFC, 0x05); put8(f, 0xFD, 0xFF); break; /* edge of 256 */
	case 4: put8(f, 0x34, (u8)rn(0x40)); break;                                         /* pointer into header */
	default: put8(f, 0x34, (u8)(rnd() | 3)); put8(f, 0x35, 0xFF); break;                  /* unaligned/garbage */
	}
}

/* extended caps at 0x100: dword header = id | ver<<16 | next<<20 */
static void ext_chain(struct fn *f)
{
	u16 off = 0x100;
	int len = (int)rn(12);
	if (rn(4) == 0) { /* maximal ext chain: every dword slot 0x100..0xFFC */
		for (u16 o = 0x100; o <= 0xFFC; o += 4)
			put32(f, o, (u32)(rn(0x30) + 1) | (1u << 16) | ((u32)(o == 0xFFC ? (rn(2) ? 0x100 : 0) : o + 4) << 20));
		return;
	}
	if (rn(3) == 0) { put32(f, 0x100, 0x00010000u | (0x100u << 20)); return; }  /* self loop */
	for (int i = 0; i < len; i++) {
		u16 next = (u16)(rn(4) == 0 ? rn(0x1000) : (u16)(off + 0x40));
		if (next >= CFG_SIZE) next = 0xFFC;
		put32(f, off, (u32)(rn(0x30) + 1) | (1u << 16) | ((u32)next << 20));
		if (rn(5) == 0) { put32(f, off, (u32)rnd()); }
		off = next ? next & 0xFFC : 0;
		if (!off) break;
	}
}

/* ---- scenarios ---- */
static void scn_caps(void)
{
	for (int d = 0; d < 6; d++) {
		struct fn *f = add_fn(0, (u8)d, 0);
		fill_ids(f, 0); cap_chain(f, 1); ext_chain(f);
		garbage_bars(f, 6);
	}
}
static void scn_bars(void)
{
	for (int d = 0; d < 8; d++) {
		struct fn *f = add_fn(0, (u8)d, (u8)(rn(2) ? 0 : 0));
		fill_ids(f, 0); garbage_bars(f, 6); cap_chain(f, 0);
		if (rn(2)) put32(f, 0x10, 0x4u | (u32)rnd() << 3);       /* 64-bit mem BAR whose upper half is garbage */
		if (rn(2)) put32(f, 0x24, 0x4u);                         /* 64-bit flag in the last BAR: runs off the end */
	}
}
static void scn_bridges(void)
{
	int n = 1 + (int)rn(10);
	for (int i = 0; i < n; i++) {
		struct fn *f = add_fn((u8)rn(4), (u8)rn(32), 0);
		fill_ids(f, 1);
		switch (rn(5)) {
		case 0: bridge_numbers(f, f->bus, f->bus, f->bus); break;           /* sec == pri */
		case 1: bridge_numbers(f, f->bus, (u8)(f->bus ? f->bus - 1 : 0), 0xFF); break; /* sec < pri */
		case 2: bridge_numbers(f, f->bus, 0, 0); break;                     /* sec 0 */
		case 3: bridge_numbers(f, f->bus, (u8)(f->bus + 1), (u8)rn(256)); break; /* sub random */
		default: bridge_numbers(f, (u8)rn(256), (u8)rn(256), (u8)rn(256)); break;
		}
		put32(f, 0x20, (u32)rnd()); put32(f, 0x24, (u32)rnd()); put32(f, 0x28, (u32)rnd());
		put32(f, 0x2C, (u32)rnd()); put32(f, 0x30, (u32)rnd());                 /* overlapping windows */
		garbage_bars(f, 2); cap_chain(f, 1);
	}
	add_fn(0, 1, 0);
}
static void scn_deep(void)
{
	/* chain of bridges, each secondary = next bus, nesting far beyond any sane cap */
	int depth = 8 + (int)rn(240);
	for (int b = 0; b < depth; b++) {
		struct fn *f = add_fn((u8)b, 0, 0);
		if (!f) break;
		fill_ids(f, 1);
		bridge_numbers(f, (u8)b, (u8)(b + 1), (u8)(rn(4) ? 0xFF : b + 1));
	}
	if (rn(2)) { /* and a loop back to bus 0 */
		struct fn *f = add_fn((u8)depth, 0, 0);
		if (f) { fill_ids(f, 1); bridge_numbers(f, (u8)depth, 0, 0xFF); }
	}
}
static void scn_many(void)
{
	/* one device with all 256 functions (8 fn x 32 dev), multifunction bit set, plus 8 fn dev */
	for (int d = 0; d < 32; d++)
		for (int fnn = 0; fnn < 8 && nfuncs < MAX_FUNCS; fnn++) {
			struct fn *f = add_fn(0, (u8)d, (u8)fnn);
			if (!f) break;
			fill_ids(f, (u8)(0x80 | (rn(8) == 0 ? 1 : 0)));
			if (rn(4) == 0) cap_chain(f, 1);
		}
}
static void scn_junk(void)
{
	int n = 1 + (int)rn(20);
	for (int i = 0; i < n; i++) {
		struct fn *f = add_fn((u8)rn(3), (u8)rn(32), (u8)rn(8));
		if (f) junk_all(f);
	}
	add_fn(0, 0, 0);
}

/* ---- structured topologies on W08's fakebus, then garbled ---- */
static void scn_fakebus(void)
{
	struct fakebus *fb = fb_new();
	cur_fb = fb;
	if (!fb) return;
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	int ndev = 1 + (int)rn(40);
	u8 nbus = 1;
	for (int i = 0; i < ndev; i++) {
		u8 bus = (u8)rn(nbus), dev = (u8)(1 + rn(31)), fnn = (u8)(rn(4) ? 0 : rn(8));
		struct fb_dev *d;
		if (rn(4) == 0 && nbus < 200) {
			u8 sec = nbus++;
			d = fb_add_bridge(fb, 0, bus, dev, fnn, 0x1b36, 0x000c, sec, (u8)(sec + rn(3)), rn(2));
		} else {
			d = fb_add_dev(fb, 0, bus, dev, fnn, 0x1af4, (u16)(0x1000 + rn(0x80)), rn(0x1000000), 0);
		}
		if (!d) continue;
		if (rn(3) == 0) fb_set_multifunction(d);
		if (rn(2)) fb_set_pcie(d);
		for (int b = 0; b < 4; b++)
			if (rn(2)) (void)fb_set_bar(d, b, (int)rn(3), 1ull << (4 + rn(30)), (int)rn(2));
		int ncap = (int)rn(6);
		for (int c = 0; c < ncap; c++) {
			switch (rn(4)) {
			case 0: (void)fb_add_msix(d, (u16)rn(2049), (u8)rn(8), (u32)rnd(), (u8)rn(8), (u32)rnd()); break;
			case 1: (void)fb_add_msi(d, (int)rn(2)); break;
			case 2: (void)fb_add_virtio_cap(d, (u8)rn(8), (u8)rn(8), (u32)rnd(), (u32)rnd()); break;
			default: (void)fb_add_cap(d, (u8)rn(0x20), (u8)(2 + rn(30))); break;
			}
		}
		if (rn(2)) (void)fb_add_ext_cap(d, (u16)rn(0x30), 1, (u16)(4 + rn(64)));
		if (rn(4) == 0) fb_cap_set_next(d, 0x40 + (int)rn(0x80), (int)(0x40 + rn(0xBC)));
		if (rn(4) == 0) fb_ext_cap_set_next(d, 0x100 + (int)rn(0x200), (int)(rn(0x1000)));
		int npoke = (int)rn(8);
		for (int k = 0; k < npoke; k++) {
			static const u8 w[3] = {1, 2, 4};
			u8 width = w[rn(3)];
			fb_poke(d, (u16)(rn(CFG_SIZE) & ~(u32)(width - 1)), width, (u32)rnd());
		}
	}
	if (rn(2)) fb_set_routing(fb, 0);
	cur_fb_legacy = rn(4) == 0;
	legacy_case = cur_fb_legacy;
	inner = cur_fb_legacy ? fb_ops_legacy(fb) : fb_ops(fb);
	active_ops = &wr_ops;
}

/* ---- mock physical memory and mapper for the MCFG/ECAM code (MOCK: this is not a real mapper) ----
 * Tables live in one exact-size heap blob at MOCK_PBASE. ax_phys_map_ro hands back a fresh malloc of
 * exactly `len` bytes, so any parser read past the length it asked for is an ASan heap-overflow. */
#define MOCK_PBASE 0x100000ull
#define MOCK_PSIZE 0x4000u
static u8 *mock_phys;
static u64 mock_rsdp;
static struct ax_boot_info mock_bi;
const struct ax_boot_info *ax_boot_info(void) { mock_bi.rsdp_phys = mock_rsdp; return &mock_bi; }
const void *ax_phys_map_ro(uint64_t phys, size_t len)
{
	budget_tick();
	if (!mock_phys || len == 0 || phys < MOCK_PBASE || phys - MOCK_PBASE > MOCK_PSIZE ||
	    len > MOCK_PSIZE - (phys - MOCK_PBASE))
		return NULL;                       /* unmapped: real mappers fail here too */
	u8 *c = malloc(len);
	memcpy(c, mock_phys + (phys - MOCK_PBASE), len);
	return c;
}
void ax_phys_unmap_ro(const void *v, size_t len) { (void)len; free((void *)v); }
static int mm_mode;   /* 0 random failures + zero-filled, 1 always fail, 2 all-ones (absent) */
void *ax_mmio_map(uint64_t phys, size_t len)
{
	if (!waive_f1 && (phys + len < phys || phys + len > (1ull << 52))) {          /* oracle: caller asked to map a wrapped / impossible range */
		oob_reports++; oob_what = "ax_mmio_map asked for a range that wraps or exceeds 2^52";
		say("BUG ax_mmio_map phys=%llx len=%zu wraps or exceeds 2^52 seed=%llu scn=%u\n", (unsigned long long)phys, len,
		    (unsigned long long)cur_seed, cur_scn);
		return NULL;
	}
	if (mm_mode == 1) return NULL;
	if (mm_mode == 0 && rn(8) == 0) return NULL;               /* injected map failure */
	void *v = calloc(1, len);                                  /* exact-size: an ECAM offset past the bus window is an ASan hit */
	if (v && mm_mode == 2) memset(v, 0xFF, len);
	return v;
}
void ax_mmio_unmap(void *v, size_t len) { (void)len; free(v); }

static void sdt_fix(u8 *t, u32 len, int bad)
{
	t[8] = 0;                                  /* revision, harmless */
	t[9] = 0;
	u8 sum = 0;
	for (u32 i = 0; i < len && i < MOCK_PSIZE; i++) if (i != 9) sum = (u8)(sum + t[i]);
	t[9] = bad ? (u8)rnd() : (u8)(0 - sum);
}
static void p32(u8 *b, u32 o, u32 v) { memcpy(b + o, &v, 4); }
static void p64(u8 *b, u32 o, u64 v) { memcpy(b + o, &v, 8); }


/* oracle: the whole window must fit below 2^52 without wrapping (128-bit arithmetic). idx<0: synthetic region (self-test). */
static void region_oracle(const struct ax_mcfg_region *r, int idx)
{
	unsigned __int128 end = (unsigned __int128)r->base + ((unsigned __int128)((unsigned)r->end_bus + 1) << 20);
	if (!waive_f1 && end > ((unsigned __int128)1 << 52)) {
		oob_reports++; oob_what = "accepted MCFG region extends beyond 2^52 (base overflow)";
		say("BUG %sregion %d base=%llx bus=%u-%u ends above 2^52 seed=%llu\n", idx < 0 ? "synthetic " : "", idx,
		    (unsigned long long)r->base, r->start_bus, r->end_bus, (unsigned long long)cur_seed);
	}
}

/* Build RSDP/XSDT/RSDT/MCFG with hostile fields, run ax_mcfg_init and the ECAM backend on them. */
static void fuzz_mcfg(void)
{
	if (!mock_phys) mock_phys = malloc(MOCK_PSIZE);
	/* poison with random bytes so unvalidated reads show as garbage, not zero */
	for (u32 i = 0; i < MOCK_PSIZE; i += 8) { u64 r = rnd(); memcpy(mock_phys + i, &r, 8); }
	u32 rsdp_o = 0x10 * rn(8), xsdt_o = 0x200, rsdt_o = 0x400, mcfg_o = 0x600;
	u8 *rs = mock_phys + rsdp_o, *xs = mock_phys + xsdt_o, *rt = mock_phys + rsdt_o, *mc = mock_phys + mcfg_o;
	int rev = rn(4) == 0 ? (int)rn(256) : (rn(2) ? 2 : 0);
	memset(rs, 0, 36);
	memcpy(rs, rn(16) ? "RSD PTR " : "RSD XXX ", 8);
	rs[15] = (u8)rev;
	p32(rs, 16, (u32)(MOCK_PBASE + rsdt_o + (rn(8) == 0 ? rn(0x1000) : 0)));
	u32 xlen = rn(4) ? 36 : (u32)rn(8192);
	p32(rs, 20, xlen);
	p64(rs, 24, MOCK_PBASE + xsdt_o + (rn(8) == 0 ? rn(0x1000) : 0));
	if (rn(16) == 0) p64(rs, 24, rnd());       /* wild XSDT pointer, maybe wrapping */
	{ u8 sum = 0; for (int i = 0; i < 20; i++) if (i != 8) sum = (u8)(sum + rs[i]); rs[8] = rn(8) ? (u8)(0 - sum) : (u8)rnd(); }
	if (xlen >= 36 && xlen <= 0x200 - 0) { u8 sum = 0; for (u32 i = 0; i < xlen; i++) if (i != 32) sum = (u8)(sum + rs[i]); rs[32] = rn(8) ? (u8)(0 - sum) : (u8)rnd(); }

	/* MCFG: header 44 bytes + n entries, with hostile length */
	u32 nent = rn(4) == 0 ? rn(300) : rn(12);
	u32 real = 44 + nent * 16;
	if (real > 0x800) real = 0x800;
	memset(mc, 0, real);
	memcpy(mc, rn(16) ? "MCFG" : "MCFX", 4);
	for (u32 e = 0; e < (real - 44) / 16; e++) {
		u8 *en = mc + 44 + e * 16;
		u64 base;
		switch (rn(6)) {
		case 0: base = rnd(); break;                                 /* garbage, unaligned */
		case 1: base = (1ull << 52) - (rn(4) << 20); break;          /* top of physical range: base overflow */
		case 2: base = 0xFFFFFFFFFFF00000ull; break;                 /* wraps past 2^64 */
		case 3: base = 0; break;
		default: base = 0xE0000000ull + ((u64)rn(8) << 28); break;
		}
		p64(en, 0, base);
		u16 seg = (u16)(rn(3) ? 0 : rn(65536)); memcpy(en + 8, &seg, 2);
		u8 sb = (u8)(rn(3) ? 0 : rn(256)), eb = (u8)(rn(3) ? 255 : rn(256));
		if (rn(8) == 0) { u8 t = sb; sb = eb; eb = t; }              /* start > end often */
		en[10] = sb; en[11] = eb;
	}
	u32 mlen;
	switch (rn(8)) {
	case 0: mlen = (u32)rn(44); break;                               /* shorter than header */
	case 1: mlen = 0xFFFFFFFFu; break;
	case 2: mlen = real + (u32)rn(0x1000); break;                    /* claims more than present */
	case 3: mlen = real - (real > 44 ? (u32)rn(16) : 0); break;      /* truncated entry */
	default: mlen = real; break;
	}
	p32(mc, 4, mlen);
	sdt_fix(mc, mlen > MOCK_PSIZE - mcfg_o ? 44 : (mlen < 44 ? mlen : mlen), rn(8) == 0);

	/* XSDT and RSDT, each pointing at the MCFG (and sometimes at junk) */
	u32 nx = rn(5) == 0 ? rn(400) : 1 + rn(3);
	u32 xl = 36 + nx * 8; if (xl > 0x200) xl = 0x200;
	memset(xs, 0, xl); memcpy(xs, rn(16) ? "XSDT" : "XSD?", 4); p32(xs, 4, rn(10) ? xl : (u32)rnd());
	for (u32 i = 0; i < (xl - 36) / 8; i++) p64(xs, 36 + i * 8, rn(3) ? MOCK_PBASE + mcfg_o : (rn(2) ? rnd() : 0));
	sdt_fix(xs, xl, rn(8) == 0);
	u32 nr = rn(5) == 0 ? rn(400) : 1 + rn(3);
	u32 rl = 36 + nr * 4; if (rl > 0x200) rl = 0x200;
	memset(rt, 0, rl); memcpy(rt, rn(16) ? "RSDT" : "RSD?", 4); p32(rt, 4, rn(10) ? rl : (u32)rnd());
	for (u32 i = 0; i < (rl - 36) / 4; i++) p32(rt, 36 + i * 4, rn(3) ? (u32)(MOCK_PBASE + mcfg_o) : (u32)rnd());
	sdt_fix(rt, rl, rn(8) == 0);

	mock_rsdp = rn(16) == 0 ? (rn(2) ? 0 : rnd()) : MOCK_PBASE + rsdp_o;
	int rc = ax_mcfg_init(mock_rsdp);
	if (rc > AX_MCFG_MAX_REGIONS || ax_mcfg_count() > AX_MCFG_MAX_REGIONS || (rc < 0 && rc < AX_MCFG_E_NOMCFG)) {
		oob_reports++; oob_what = "ax_mcfg_init returned impossible value";
		say("BUG ax_mcfg_init rc=%d count=%d seed=%llu\n", rc, ax_mcfg_count(), (unsigned long long)cur_seed);
	}
	for (int i = 0; i < ax_mcfg_count(); i++) {
		const struct ax_mcfg_region *r = ax_mcfg_region(i);
		if (!r || r->start_bus > r->end_bus || (r->base & 0xFFFFF)) {
			oob_reports++; oob_what = "accepted malformed MCFG region";
			say("BUG accepted region %d base=%llx bus=%u-%u seg=%u seed=%llu\n", i,
			    r ? (unsigned long long)r->base : 0ull, r ? r->start_bus : 0, r ? r->end_bus : 0, r ? r->seg : 0,
			    (unsigned long long)cur_seed);
		}
		if (r) region_oracle(r, i);
		for (int j = 0; r && j < i; j++) {
			const struct ax_mcfg_region *q = ax_mcfg_region(j);
			if (q && q->seg == r->seg && r->start_bus <= q->end_bus && r->end_bus >= q->start_bus) {
				oob_reports++; oob_what = "overlapping MCFG regions accepted";
				say("BUG regions %d and %d overlap seed=%llu\n", j, i, (unsigned long long)cur_seed);
			}
		}
	}
	struct ax_pci_ops eo;
	memset(&eo, 0, sizeof eo);
	if (ax_pci_ecam_init_rsdp(mock_rsdp, &eo) > 0 && eo.read && eo.write) {
		for (int k = 0; k < 64; k++) {
			struct ax_pci_addr a = { (u16)(rn(4) ? 0 : rn(65536)), (u8)rn(256), (u8)rn(40), (u8)rn(10) };
			u8 w = (u8)(1u << rn(3)); if (rn(8) == 0) w = (u8)rn(9);
			u16 off = (u16)(rn(8) ? rn(4096) : rn(65536));
			(void)eo.read(eo.ctx, a, off, w);
			eo.write(eo.ctx, a, off, w, (u32)rnd());
		}
	}
	ax_pci_ecam_shutdown();
}

static void (*const scenarios[])(void) = {
	scn_caps, scn_bars, scn_bridges, scn_deep, scn_many, scn_junk, scn_fakebus,
};
#define NSCN ((unsigned)(sizeof scenarios / sizeof scenarios[0]))


/* ---- deliberate faults, to prove the detectors work (enabled by --inject MODE; never in normal runs) ----
 * A stand-in "parser" that misbehaves on a magic input (vendor 0xDEAD device 0xBEEF at 00:1f.7). */
#define MAGIC_ADDR ((struct ax_pci_addr){0, 0, 31, 7})
static void inject_fault(void)
{
	if (!inject || ax_pci_read32(MAGIC_ADDR, 0) != 0xBEEFDEADu) return;
	say("INJECT %s: magic input seen, misbehaving on purpose. seed=%llu\n", inject, (unsigned long long)cur_seed);
	if (!strcmp(inject, "hang"))      for (;;) (void)ax_pci_read32(MAGIC_ADDR, 0);       /* spins on config reads: budget detector */
	else if (!strcmp(inject, "spin")) for (;;) __asm__ volatile("" ::: "memory");        /* pure CPU spin: needs the alarm */
	else if (!strcmp(inject, "oob"))  { u8 *b = malloc(16); volatile u8 x = b[16 + rn(8)]; (void)x; free(b); } /* ASan heap-overflow */
	else if (!strcmp(inject, "wrap")) {   /* f1-style wrapped region fed straight to the oracles: they must fire */
		struct ax_mcfg_region w = { 0xFFFFFFFFFFF00000ull, 0, 1, 1 };
		region_oracle(&w, -1);
		free(ax_mmio_map(w.base, 2ull << 20));   /* phys+len wraps past 2^64 */
	}
	else if (!strcmp(inject, "legacy")) (void)ax_pci_read32(MAGIC_ADDR, 0x100);        /* ext-space read outside the ext lookup, legacy view */
	else if (!strcmp(inject, "badop")) (void)ax_pci_read32(MAGIC_ADDR, 4094);            /* misaligned, runs past 4096 */
}

/* ---- run the real parsers over the model ---- */
static struct ax_pci_dev devs[AX_PCI_MAX_DEVS + 8];

static void run_parsers(void)
{
	ax_pci_set_ops(active_ops);
	int n = ax_pci_enumerate(devs, AX_PCI_MAX_DEVS);
	if (n < 0 || n > AX_PCI_MAX_DEVS) {
		oob_reports++; oob_what = "enumerate returned count outside 0..AX_PCI_MAX_DEVS";
		say("BUG enumerate returned %d seed=%llu scn=%u\n", n, (unsigned long long)cur_seed, cur_scn);
		return;
	}
	st_devs += (unsigned)n; if (n) st_cases_with_devs++; if ((unsigned)n > st_max_devs) st_max_devs = (unsigned)n;
	for (int i = 0; i < n; i++) {
		struct ax_pci_dev *d = &devs[i];
		if ((d->header_type & 0x7f) == 1) st_bridges++;
		(void)ax_pci_probe_bars(d);
		u16 c = ax_pci_find_cap(d, 0x09);
		if (c) st_caps++;
		(void)ax_pci_find_cap(d, (u8)rn(256));
		in_ext = 1; (void)ax_pci_find_ext_cap(d, (u16)rn(0x10000)); in_ext = 0;
		struct ax_pci_msix mx;
		memset(&mx, 0, sizeof mx);
		(void)ax_pci_msix_info(d, &mx);
		struct ax_pci_msi mi; memset(&mi, 0, sizeof mi);
		(void)ax_pci_msi_info(d, &mi);
		u16 prev = 0, off = 0;
		for (int k = 0; k < 64 && ax_pci_next_vendor_cap(d, prev, &off) > 0; k++) {
			if (off == prev) { oob_reports++; oob_what = "vendor cap iteration did not advance";
				say("BUG next_vendor_cap stuck seed=%llu scn=%u\n", (unsigned long long)cur_seed, cur_scn); break; }
			{ struct ax_pci_virtio_cap vc; memset(&vc, 0, sizeof vc); (void)ax_pci_virtio_cap(d, off, &vc); }
			prev = off;
		}
		{ struct ax_pci_virtio_cap vc; memset(&vc, 0, sizeof vc);   /* also hostile offsets: not a real vendor cap */
		  (void)ax_pci_virtio_cap(d, (u16)rn(0x1100), &vc); }
		(void)c;
	}
	inject_fault();
	(void)ax_pci_find(0x1234, 0x5678, (int)rn(4));
	(void)ax_pci_find_class(0x060400, 0xFFFF00, (int)rn(4));
}

/* TODO(MCFG): once W03's pci_mcfg.c entry point is on agent/L01, add fuzz_mcfg(): hand-built
 * RSDP/XSDT/MCFG blobs with bad lengths (length < header, length > buffer, entry count
 * overflow, rev 0/2 mixes, bad checksums, bus start > end), run under the same budget. */


/* ---- ax_pci_init end to end: real pci_init/pci_legacy over W08's fake ports, ECAM maps failing or empty ----
 * Oracle (W12 f3): when the legacy ports can see a device but ECAM was chosen and yields nothing,
 * ax_pci_init must not leave the bus empty (it must fall back to legacy). */
static void build_good_mcfg(u32 nregions)
{
	if (!mock_phys) mock_phys = malloc(MOCK_PSIZE);
	memset(mock_phys, 0, 0x800);
	u8 *rs = mock_phys, *xs = mock_phys + 0x200, *mc = mock_phys + 0x600;
	memcpy(rs, "RSD PTR ", 8); rs[15] = 2; p32(rs, 20, 36); p64(rs, 24, MOCK_PBASE + 0x200);
	{ u8 sum = 0; for (int i = 0; i < 20; i++) if (i != 8) sum = (u8)(sum + rs[i]); rs[8] = (u8)(0 - sum); }
	{ u8 sum = 0; for (int i = 0; i < 36; i++) if (i != 32) sum = (u8)(sum + rs[i]); rs[32] = (u8)(0 - sum); }
	memcpy(mc, "MCFG", 4); p32(mc, 4, 44 + 16 * nregions);
	for (u32 e = 0; e < nregions; e++) { u8 *en = mc + 44 + 16 * e; p64(en, 0, 0xE0000000ull + ((u64)e << 28)); en[10] = 0; en[11] = 15; }
	sdt_fix(mc, 44 + 16 * nregions, 0);
	memcpy(xs, "XSDT", 4); p32(xs, 4, 44); p64(xs, 36, MOCK_PBASE + 0x600);
	sdt_fix(xs, 44, 0);
	mock_rsdp = MOCK_PBASE;
}

static struct ax_pci_dev init_devs[AX_PCI_MAX_DEVS];
static void fuzz_init(void)
{
	struct fakebus *fb = fb_new();
	if (!fb) return;
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	int nd = (int)rn(6);
	for (int i = 0; i < nd; i++) {
		struct fb_dev *d = fb_add_dev(fb, 0, 0, (u8)(1 + i), 0, 0x1af4, (u16)(0x1000 + i), 0x010000, 0);
		if (d && rn(2)) (void)fb_set_bar(d, 0, FB_BAR_MEM32, 1ull << (4 + rn(20)), 0);
		if (d && rn(4) == 0) fb_poke(d, (u16)(rn(256) & ~3u), 4, (u32)rnd());
	}
	fb_ports_attach(fb);
	build_good_mcfg(1 + rn(3));
	mm_mode = 1 + (int)rn(2);                  /* ECAM unusable: maps fail, or read as all-ones */
	int rc = ax_pci_init();
	int found = ax_pci_enumerate(init_devs, AX_PCI_MAX_DEVS);
	if (found < 0 || found > AX_PCI_MAX_DEVS) { oob_reports++; oob_what = "ax_pci_enumerate after init out of range"; }
	else if (found == 0 && !waive_f3) {
		oob_reports++; oob_what = "ax_pci_init left no devices although legacy ports see a host bridge (no fallback when ECAM yields nothing)";
		say("BUG ax_pci_init rc=%d, 0 devices, legacy ports see %d device(s), ECAM mm_mode=%d seed=%llu\n", rc, 1 + nd, mm_mode,
		    (unsigned long long)cur_seed);
	}
	mm_mode = 0;
	ax_pci_ecam_shutdown();
	fb_free(fb);
}

/* ---- driver ---- */
static void on_death(void)
{
	char b[160];
	int n = snprintf(b, sizeof b, "MOCK FUZZ DEATH seed=%llu scn=%u (replay: --seed %llu --iters 1 -v)\n",
	                 (unsigned long long)cur_seed, cur_scn, (unsigned long long)cur_seed);
	if (n > 0) (void)!write(2, b, (size_t)n);
}
static void on_alarm(int s)
{
	(void)s;
	char b[160];
	int n = snprintf(b, sizeof b, "MOCK FUZZ HANG/TIMEOUT after %us seed=%llu scn=%u\n",
	                 wall_seconds, (unsigned long long)cur_seed, cur_scn);
	if (n > 0) (void)!write(2, b, (size_t)n);
	_exit(3);
}

static int run_one(u64 seed)
{
	cur_seed = seed;
	seed_rng(seed);
	nfuncs = 0; accesses = 0; oob_reports = 0;
	active_ops = &own_ops; cur_fb = NULL; cur_fb_legacy = 0; in_ext = 0;
	legacy_case = rn(4) == 0;
	cur_scn = rn(NSCN);
	if (inject && seed % 50 == 0) {      /* force the magic device into a case */
		cur_scn = 0;
		if (!strcmp(inject, "legacy")) legacy_case = 1;
		struct fn *m = add_fn(0, 31, 7);
		if (m) { put16(m, 0, 0xDEAD); put16(m, 2, 0xBEEF); }
	}
	scenarios[cur_scn]();
	if (setjmp(hang_jmp)) {
		in_case = 0;
		if (cur_fb) { fb_free(cur_fb); cur_fb = NULL; }
		say("BUG HANG: >%u config accesses, parser not terminating. seed=%llu scn=%u\n",
		    ACCESS_BUDGET, (unsigned long long)seed, cur_scn);
		return 1;
	}
	in_case = 1;
	run_parsers();
	fuzz_mcfg();
	if (seed % 4 == 0) fuzz_init();
	in_case = 0;
	if (cur_fb && !cur_fb_legacy && cur_fb->bad_access) { oob_reports++; oob_what = "fakebus counted bad (misaligned/oversize) access"; say("BUG fakebus bad_access=%u seed=%llu scn=%u\n", cur_fb->bad_access, (unsigned long long)cur_seed, cur_scn);
		for (unsigned k = 0; k < 256 && k < cur_fb->log_n; k++) { const struct fb_access *l = fb_log_at(cur_fb, k); if (l && !l->valid) { say("  invalid access: %s %02x:%02x.%x off=0x%x width=%u\n", l->is_write ? "write" : "read", l->addr.bus, l->addr.dev, l->addr.fn, l->off, l->width); break; } } }
	if (cur_fb) { fb_free(cur_fb); cur_fb = NULL; }
	st_accesses += accesses;
	return oob_reports ? 1 : 0;
}

int main(int argc, char **argv)
{
	u64 seed0 = 0xA11CE5EEDULL;
	{ const char *e = getenv("AX_FUZZ_WAIVE");   /* e.g. AX_FUZZ_WAIVE=f1 for run.sh, which cannot pass arguments */
	  if (e) { waive_f1 = strstr(e, "f1") != NULL; waive_f3 = strstr(e, "f3") != NULL; } }
	unsigned iters = 60000;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed0 = strtoull(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--iters") && i + 1 < argc) iters = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--check-dumpable")) { printf("MOCK dumpable=%d\n", prctl(PR_GET_DUMPABLE)); return prctl(PR_GET_DUMPABLE) == 0 ? 0 : 1; }
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "--maxfail") && i + 1 < argc) maxfail = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--waive") && i + 1 < argc) { const char *w = argv[++i]; waive_f1 = strstr(w, "f1") != NULL; waive_f3 = strstr(w, "f3") != NULL; }
		else if (!strcmp(argv[i], "--inject") && i + 1 < argc) inject = argv[++i];
		else if (!strcmp(argv[i], "--wall") && i + 1 < argc) { wall_seconds = (unsigned)strtoul(argv[++i], NULL, 0); if (wall_seconds < 1 || wall_seconds > WALL_SECONDS) wall_seconds = WALL_SECONDS; }
		else { fprintf(stderr, "usage: %s [--seed N] [--iters N] [-v] [--wall SECS<=60] [--maxfail N] [--waive f1,f3] [--inject hang|spin|oob|badop|legacy|wrap]\n", argv[0]); return 2; }
	}
	if (iters > 1000000) iters = 1000000;
#ifdef HAVE_SAN
	__sanitizer_set_death_callback(on_death);
#endif
	signal(SIGALRM, on_alarm);
	alarm(wall_seconds);
	say("MOCK pci fuzz: hostile in-memory config space, not real hardware. seed0=%llu iters=%u\n",
	    (unsigned long long)seed0, iters);
	unsigned fails = 0, done = 0;
	time_t t0 = time(NULL);
	for (unsigned i = 0; i < iters; i++) {
		if (time(NULL) - t0 >= (time_t)(wall_seconds > 10 ? wall_seconds - 10 : 1)) {   /* soft deadline, well before the alarm */
			say("MOCK time budget reached: stopping early after %u of %u cases\n", done, iters);
			break;
		}
		done++;
		u64 s = seed0 + i;           /* each case's seed is directly replayable */
		if (run_one(s)) {
			fails++;
			say("MOCK FAIL case %u seed=%llu scn=%u (%s)\n", i, (unsigned long long)s, cur_scn,
			    oob_what ? oob_what : "see above");
			if (fails >= maxfail) { say("too many failures, stopping\n"); break; }
		}
	}
	say("MOCK coverage: cases_with_devices=%lu total_devs=%lu max_devs=%lu bridges=%lu vendor_caps_found=%lu config_accesses=%lu\n",
	    st_cases_with_devs, st_devs, st_max_devs, st_bridges, st_caps, st_accesses);
	say("MOCK pci fuzz done: %u of %u cases run, %u failing cases (sanitizer crashes abort earlier with seed on stderr)\n", done, iters, fails);
	fflush(stdout);
	return fails ? 1 : 0;
}
