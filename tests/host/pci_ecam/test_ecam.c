/* SPDX-License-Identifier: MIT */
/* Host test for kernel/drivers/pci/pci_mcfg.c and pci_ecam.c.
 * MOCK: the firmware tables are hand-built in a fake physical memory arena, ax_phys_map_ro
 * returns an exact-size heap COPY (so ASAN catches any read past the requested length) and
 * ax_mmio_map hands out plain memory. No real ACPI, no real ECAM, no hardware. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ax/types.h>
#include <ax/pci.h>
#include <ax/boot.h>
#include "../../../kernel/drivers/pci/pci_ecam.h"
#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>
static void ax_crash_exit(int sig) { (void)sig; _exit(99); }   /* a crash exits, it never dumps */
__attribute__((constructor)) static void ax_nodump(void)
{
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL };
	for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
		signal(sigs[i], ax_crash_exit);
}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ---- mock fake physical memory: [ARENA_BASE, ARENA_BASE+ARENA_SZ) ---- */
#define ARENA_BASE 0x100000ull
#define ARENA_SZ   0x10000
static u8 arena[ARENA_SZ];
static int ro_live, ro_calls, ro_fail_at = -1;
struct ro { void *p; };
const void *ax_phys_map_ro(uint64_t phys, size_t len)
{
    if (ro_fail_at >= 0 && ro_calls++ == ro_fail_at) return NULL;
    if (ro_fail_at < 0) ro_calls++;
    if (phys < ARENA_BASE || len == 0 || phys + len < phys || phys + len > ARENA_BASE + ARENA_SZ)
        return NULL;
    void *c = malloc(len);
    memcpy(c, arena + (phys - ARENA_BASE), len);
    ro_live++;
    return c;
}
void ax_phys_unmap_ro(const void *v, size_t len) { (void)len; ro_live--; free((void *)v); }

/* ---- mock ECAM: window covering 0xB0000000 + 16 buses ---- */
#define ECAM_PHYS 0xB0000000ull
#define ECAM_BUSES 16
static u8 *ecam_buf;
static int mm_calls, mm_live, mm_fail;
static uint64_t mm_last_phys, mm_fail_phys = ~0ull;
void *ax_mmio_map(uint64_t phys, size_t len)
{
    mm_calls++;
    mm_last_phys = phys;
    if (mm_fail || phys == mm_fail_phys) return NULL;
    if (phys < ECAM_PHYS || phys + len > ECAM_PHYS + ((u64)ECAM_BUSES << 20)) return NULL;
    mm_live++;
    return ecam_buf + (phys - ECAM_PHYS);
}
void ax_mmio_unmap(void *v, size_t len) { (void)v; (void)len; mm_live--; }
static u64 mock_rsdp;
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; b.rsdp_phys = mock_rsdp; return &b; }
void printk(const char *f, ...) { (void)f; /* quiet */ }

/* ---- table builders ---- */
static void put16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void put32(u8 *p, u32 v) { put16(p, v); put16(p + 2, v >> 16); }
static void put64(u8 *p, u64 v) { put32(p, v); put32(p + 4, v >> 32); }
static void fix(u8 *t, u32 len, u32 csum_off) { t[csum_off] = 0; u8 s = 0; for (u32 i = 0; i < len; i++) s += t[i]; t[csum_off] = -s; }
static void sdt(u8 *t, const char *sig, u32 len)
{
    memset(t, 0, len); memcpy(t, sig, 4); put32(t + 4, len); t[8] = 1; memcpy(t + 10, "AXVTST", 6);
    fix(t, len, 9);
}
#define P(off) (ARENA_BASE + (off))
#define A(off) (arena + (off))
/* layout: RSDP @0, XSDT @0x100, RSDT @0x200, FACP @0x300, MCFG @0x400 */
struct ent { u64 base; u16 seg; u8 s, e; };
static void build(int rev, int n, const struct ent *e)
{
    memset(arena, 0, sizeof arena);
    u32 mlen = 44 + 16 * n;
    sdt(A(0x400), "MCFG", mlen);
    for (int i = 0; i < n; i++) { u8 *p = A(0x400) + 44 + 16 * i; put64(p, e[i].base); put16(p + 8, e[i].seg); p[10] = e[i].s; p[11] = e[i].e; }
    fix(A(0x400), mlen, 9);
    sdt(A(0x300), "FACP", 244);
    sdt(A(0x100), "XSDT", 36 + 16);
    put64(A(0x100) + 36, P(0x300)); put64(A(0x100) + 44, P(0x400)); fix(A(0x100), 52, 9);
    sdt(A(0x200), "RSDT", 36 + 8);
    put32(A(0x200) + 36, P(0x300)); put32(A(0x200) + 40, P(0x400)); fix(A(0x200), 44, 9);
    memcpy(A(0), "RSD PTR ", 8); memcpy(A(9), "AXVTST", 6); A(0)[15] = rev; put32(A(0) + 16, P(0x200));
    fix(A(0), 20, 8);
    if (rev >= 2) { put32(A(0) + 20, 36); put64(A(0) + 24, P(0x100)); fix(A(0), 36, 32); }
}
static const struct ent good[] = { {ECAM_PHYS, 0, 0, 15}, {0xC0000000ull, 1, 0, 255} };

static void t_parse(void)
{
    build(2, 2, good);
    CHECK(ax_mcfg_init(P(0)) == 2);
    CHECK(ro_live == 0);
    CHECK(ax_mcfg_region(0)->base == ECAM_PHYS && ax_mcfg_region(0)->end_bus == 15);
    CHECK(ax_mcfg_region(1)->seg == 1 && ax_mcfg_region(1)->end_bus == 255);
    CHECK(ax_mcfg_region(2) == NULL && ax_mcfg_region(-1) == NULL);
    CHECK(ax_mcfg_find(0, 15) == 0 && ax_mcfg_find(0, 16) == -1 && ax_mcfg_find(1, 200) == 1);
    build(0, 2, good);                         /* rev 0 goes through the RSDT */
    CHECK(ax_mcfg_init(P(0)) == 2 && ro_live == 0);
    build(2, 2, good); put64(A(0) + 24, 0); fix(A(0), 36, 32);   /* rev 2 with no XSDT: RSDT fallback */
    CHECK(ax_mcfg_init(P(0)) == 2);
    build(2, 2, good); A(0x100)[9] ^= 1;       /* bad XSDT checksum: RSDT fallback */
    CHECK(ax_mcfg_init(P(0)) == 2 && ro_live == 0);
}

static void t_math(void)
{
    CHECK(ax_ecam_offset(0, 0, 0, 0) == 0);
    CHECK(ax_ecam_offset(1, 0, 0, 0) == 0x100000);
    CHECK(ax_ecam_offset(0, 1, 0, 0) == 0x8000);
    CHECK(ax_ecam_offset(0, 0, 1, 0) == 0x1000);
    CHECK(ax_ecam_offset(0, 0, 0, 0xfff) == 0xfff);
    CHECK(ax_ecam_offset(0xff, 31, 7, 0xfff) == 0x0fffffff);
    CHECK(ax_ecam_offset(2, 3, 4, 0x10) == ((2u << 20) | (3u << 15) | (4u << 12) | 0x10));
}

static void expect(const char *what, int want)
{
    int got = ax_mcfg_init(P(0));
    if (got != want) { fails++; printf("FAIL %s: got %d want %d\n", what, got, want); }
    checks++;
    CHECK(ro_live == 0);                       /* never leaks a mapping, even on error */
}

static void t_malformed(void)
{
    CHECK(ax_mcfg_init(0) == AX_MCFG_E_NORSDP);
    CHECK(ax_mcfg_init(0xFFFFFFFFFFFFF000ull) == AX_MCFG_E_RSDP);        /* wraps / beyond phys limit */
    CHECK(ax_mcfg_init(0x50000000ull) == AX_MCFG_E_MAP);                 /* not in arena */
    build(2, 2, good); A(0)[0] = 'X';                    expect("bad rsdp sig", AX_MCFG_E_RSDP);
    build(2, 2, good); A(0)[8] ^= 1;                     expect("bad rsdp csum", AX_MCFG_E_RSDP);
    build(2, 2, good); A(0)[32] ^= 1;                    expect("bad ext csum", AX_MCFG_E_RSDP);
    build(2, 2, good); put32(A(0) + 20, 0xFFFFFFFFu); fix(A(0), 36, 32); expect("rsdp len huge", AX_MCFG_E_RSDP);
    build(2, 2, good); put32(A(0) + 20, 10); fix(A(0), 36, 32);          expect("rsdp len short", AX_MCFG_E_RSDP);
    build(2, 2, good); put32(A(0x100) + 4, 0xFFFFFFFFu);                 expect("xsdt len huge -> RSDT fallback", 2);
    build(2, 2, good); put32(A(0x100) + 4, 4); put32(A(0x200) + 4, 4);   expect("root len < header", AX_MCFG_E_NOROOT);
    build(2, 2, good); put32(A(0x100) + 4, 0x40000);                     /* claims past arena entry */
    put32(A(0x200) + 4, 0x40000);                        expect("root len past arena", AX_MCFG_E_NOROOT);
    build(2, 2, good); put32(A(0x100) + 4, 0x7FFF0);     put32(A(0x200) + 4, 0x7FFF0); expect("root len > 1MiB cap", AX_MCFG_E_NOROOT);
    build(2, 2, good); put64(A(0x100) + 36, 0); put64(A(0x100) + 44, 0); fix(A(0x100), 52, 9);
    put32(A(0x200) + 36, 0); put32(A(0x200) + 40, 0); fix(A(0x200), 44, 9); expect("null entries", AX_MCFG_E_NOMCFG);
    build(2, 2, good); put64(A(0x100) + 44, 0xFFFFFFFFFFFFFFF0ull); fix(A(0x100), 52, 9);
    put32(A(0x200) + 40, 0xFFFFFFF0u); fix(A(0x200), 44, 9);             expect("entry addr wraps", AX_MCFG_E_NOMCFG);
    build(2, 2, good); A(0x400)[9] ^= 1;                 expect("bad mcfg csum", AX_MCFG_E_NOMCFG);
    build(2, 2, good); put32(A(0x400) + 4, 20); fix(A(0x400), 20, 9);    expect("mcfg len < header", AX_MCFG_E_NOMCFG);
    build(2, 2, good); put32(A(0x400) + 4, 44 + 16 + 7); fix(A(0x400), 44 + 23, 9);  expect("mcfg partial trailing entry", 1);
    { struct ent b = {ECAM_PHYS, 0, 9, 3};  build(2, 1, &b); expect("start>end", AX_MCFG_E_NOMCFG); }
    { struct ent b = {ECAM_PHYS + 0x1000, 0, 0, 3}; build(2, 1, &b); expect("base not 1MiB aligned", AX_MCFG_E_NOMCFG); }
    { struct ent b = {0, 0, 0, 3};          build(2, 1, &b); expect("base 0", AX_MCFG_E_NOMCFG); }
    /* L01-W12 f1_mcfg_wrap: base near 2^64 wrapped the range check and bus 1 mapped phys 0 */
    { struct ent b = {0xFFFFFFFFFFF00000ull, 0, 1, 1}; build(2, 1, &b); expect("W12 wrap base near 2^64, bus 1-1", AX_MCFG_E_NOMCFG); }
    { struct ent b = {0xFFFFFFFFFFF00000ull, 0, 0, 0}; build(2, 1, &b); expect("base near 2^64, bus 0-0", AX_MCFG_E_NOMCFG); }
    { struct ent b = {0xFFFFFFFFFFF00000ull, 0, 0, 255}; build(2, 1, &b); expect("base near 2^64, all buses", AX_MCFG_E_NOMCFG); }
    { struct ent b = {1ull << 52, 0, 0, 0}; build(2, 1, &b); expect("base == 2^52", AX_MCFG_E_NOMCFG); }
    { struct ent b = {(1ull << 52) - (1ull << 20), 0, 0, 0}; build(2, 1, &b); expect("last 1 MiB below 2^52 is accepted", 1); }
    { struct ent b = {(1ull << 52) - (1ull << 20), 0, 0, 1}; build(2, 1, &b); expect("one bus past 2^52 rejected", AX_MCFG_E_NOMCFG); }
    { struct ent b = {0xFFF00000ull, 0, 255, 255}; build(2, 1, &b); expect("bus 255 at 4 GiB edge is fine", 1); }
    { struct ent b = {(1ull << 52) - (1ull << 20), 0, 0, 255}; build(2, 1, &b); expect("window beyond phys limit", AX_MCFG_E_NOMCFG); }
    { struct ent b[2] = {{ECAM_PHYS, 0, 0, 15}, {0xD0000000ull, 0, 8, 20}}; build(2, 2, b); expect("overlapping bus range same seg", 1); }
    { struct ent b[12]; for (int i = 0; i < 12; i++) { b[i].base = 0x80000000ull + ((u64)i << 28); b[i].seg = i; b[i].s = 0; b[i].e = 255; }
      build(2, 12, b); expect("more entries than cap", AX_MCFG_MAX_REGIONS); }
    /* every mapping failing at every step must fail cleanly */
    build(2, 2, good);
    for (int k = 0; k < 12; k++) { ro_calls = 0; ro_fail_at = k; int r = ax_mcfg_init(P(0)); CHECK(r <= 2); CHECK(ro_live == 0); }
    ro_fail_at = -1;
}

/* deterministic fuzz: flip random bytes in the tables, size is bounded by the arena (64 KiB) */
static void t_fuzz(void)
{
    unsigned seed = 12345; printf("fuzz seed %u iterations 20000\n", seed); srand(seed);
    for (int it = 0; it < 20000; it++) {
        build(rand() & 3 ? 2 : 0, 2, good);
        int flips = 1 + rand() % 6;
        while (flips--) { int off = (rand() & 1) ? rand() % 0x500 : rand() % 64; A(off)[0] = rand(); }
        if ((rand() & 3) == 0) { u8 *e = A(0x400) + 44; for (int k = 0; k < 8; k++) e[k] = rand(); if (rand() & 1) e[7] = 0xFF; fix(A(0x400), 60, 9); }
        if (rand() & 1) { fix(A(0), 20, 8); }
        int r = ax_mcfg_init(P(0));
        if (r > AX_MCFG_MAX_REGIONS) { CHECK(0); }
        for (int i = 0; i < ax_mcfg_count(); i++) {
            const struct ax_mcfg_region *g = ax_mcfg_region(i);
            if (g->start_bus > g->end_bus || (g->base & 0xfffff)) { CHECK(0); }
            /* no wrap: whole window below 2^52, so base + (bus << 20) can never reach 0 */
            if (g->base >= (1ull << 52) || g->base + ((u64)(g->end_bus + 1) << 20) > (1ull << 52)) { CHECK(0); }
        }
        if (ro_live) { CHECK(0); ro_live = 0; }
    }
    CHECK(1);
}

static struct ax_pci_addr ad(u16 s, u8 b, u8 d, u8 f) { struct ax_pci_addr a = {s, b, d, f}; return a; }

static void t_access(void)
{
    struct ax_pci_ops ops;
    build(2, 2, good);
    mm_calls = 0; mm_live = 0; mm_fail = 0;
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == 2);
    mock_rsdp = 0;
    CHECK(ax_pci_ecam_init(&ops) == AX_MCFG_E_NORSDP);
    mock_rsdp = P(0);
    CHECK(ax_pci_ecam_init(&ops) == 2 && ops.read && ops.write);
    CHECK(mm_calls == 0);                                   /* nothing mapped until first access */
    /* device 3:1 on bus 2: plant a dword at register 0x10 and look at it at every width */
    u8 *cfg = ecam_buf + ((u64)2 << 20) + (3 << 15) + (1 << 12);
    put32(cfg + 0x10, 0xA1B2C3D4u);
    struct ax_pci_addr a = ad(0, 2, 3, 1);
    CHECK(ops.read(ops.ctx, a, 0x10, 4) == 0xA1B2C3D4u);
    CHECK(ops.read(ops.ctx, a, 0x10, 2) == 0xC3D4u);
    CHECK(ops.read(ops.ctx, a, 0x12, 2) == 0xA1B2u);
    CHECK(ops.read(ops.ctx, a, 0x13, 1) == 0xA1u);
    CHECK(mm_calls == 1);                                   /* one bus -> one map, then cached */
    ops.read(ops.ctx, ad(0, 2, 5, 0), 0, 4);
    CHECK(mm_calls == 1);
    ops.read(ops.ctx, ad(0, 7, 0, 0), 0, 4);
    CHECK(mm_calls == 2);
    /* writes touch only their own bytes */
    memset(cfg + 0x40, 0x11, 16);
    ops.write(ops.ctx, a, 0x41, 1, 0xAB);
    CHECK(cfg[0x40] == 0x11 && cfg[0x41] == 0xAB && cfg[0x42] == 0x11);
    ops.write(ops.ctx, a, 0x44, 2, 0xBEEF);
    CHECK(cfg[0x44] == 0xEF && cfg[0x45] == 0xBE && cfg[0x46] == 0x11 && cfg[0x43] == 0x11);
    ops.write(ops.ctx, a, 0x48, 4, 0x01020304u);
    CHECK(cfg[0x48] == 4 && cfg[0x4b] == 1 && cfg[0x4c] == 0x11);
    /* absent / invalid targets read all-ones of the right width, writes are dropped */
    CHECK(ops.read(ops.ctx, ad(0, 16, 0, 0), 0, 4) == 0xFFFFFFFFu);      /* bus outside window */
    CHECK(ops.read(ops.ctx, ad(5, 0, 0, 0), 0, 2) == 0xFFFFu);           /* unknown segment */
    CHECK(ops.read(ops.ctx, a, 0x10, 3) == 0xFFFFFFFFu);                 /* bad width */
    CHECK(ops.read(ops.ctx, a, 0x11, 2) == 0xFFFFu);                     /* unaligned */
    CHECK(ops.read(ops.ctx, a, 0x13, 4) == 0xFFFFFFFFu);
    CHECK(ops.read(ops.ctx, a, 4096, 1) == 0xFFu);                       /* off past 4095 */
    CHECK(ops.read(ops.ctx, a, 0xFFFE, 4) == 0xFFFFFFFFu);
    CHECK(ops.read(ops.ctx, ad(0, 2, 32, 0), 0, 4) == 0xFFFFFFFFu);      /* dev > 31 */
    CHECK(ops.read(ops.ctx, ad(0, 2, 0, 8), 0, 4) == 0xFFFFFFFFu);       /* fn > 7 */
    ops.write(ops.ctx, ad(0, 16, 0, 0), 0, 4, 0x12345678u);              /* must not crash */
    CHECK(ops.read(ops.ctx, a, 0xFFC, 4) == 0);                          /* last dword in range */
    CHECK(mm_live == 2);
    ax_pci_ecam_shutdown();
    CHECK(mm_live == 0 && ax_mcfg_count() == 0);
    /* map failure: reads all-ones, nothing cached, recovers when mapping works again */
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == 2);
    mm_fail = 1;
    CHECK(ops.read(ops.ctx, a, 0x10, 4) == 0xFFFFFFFFu);
    mm_fail = 0;
    CHECK(ops.read(ops.ctx, a, 0x10, 4) == 0xA1B2C3D4u);
    /* re-init drops the old mappings first */
    int live = mm_live;
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == 2 && mm_live == live - 1);
    ax_pci_ecam_shutdown();
    CHECK(mm_live == 0);
}

/* base is the BUS-0 address even when start_bus != 0 (Linux convention, see pci_ecam.h) */
static void t_start_bus(void)
{
    struct ax_pci_ops ops;
    static const struct ent sb[] = { {ECAM_PHYS, 0, 1, 3} };
    build(2, 1, sb);
    mm_calls = 0;
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == 1);
    put32(ecam_buf + ((u64)1 << 20) + 0x10, 0x11223344u);
    put32(ecam_buf + ((u64)3 << 20) + 0x10, 0x55667788u);
    CHECK(ops.read(ops.ctx, ad(0, 1, 0, 0), 0x10, 4) == 0x11223344u);
    CHECK(mm_last_phys == ECAM_PHYS + (1ull << 20));         /* bus 1 at base + 1 MiB, NOT at base */
    CHECK(ops.read(ops.ctx, ad(0, 3, 0, 0), 0x10, 4) == 0x55667788u);
    CHECK(mm_last_phys == ECAM_PHYS + (3ull << 20));
    CHECK(ops.read(ops.ctx, ad(0, 0, 0, 0), 0x10, 4) == 0xFFFFFFFFu);   /* bus 0 not decoded */
    CHECK(ops.read(ops.ctx, ad(0, 4, 0, 0), 0x10, 4) == 0xFFFFFFFFu);
    CHECK(mm_calls == 2);
    CHECK(ecam_bus_offset(ax_mcfg_region(0), 2) == 0x200000);
    ax_pci_ecam_shutdown();
    memset(ecam_buf, 0, 4u << 20);
}

/* a failed map on one bus must not disturb the others, and is retried */
static void t_partial_map_failure(void)
{
    struct ax_pci_ops ops;
    build(2, 2, good);
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == 2);
    put32(ecam_buf + ((u64)2 << 20), 0xCAFEF00Du);
    put32(ecam_buf + ((u64)5 << 20), 0xBEEF0005u);
    mm_fail_phys = ECAM_PHYS + (5ull << 20);
    CHECK(ops.read(ops.ctx, ad(0, 2, 0, 0), 0, 4) == 0xCAFEF00Du);
    CHECK(ops.read(ops.ctx, ad(0, 5, 0, 0), 0, 4) == 0xFFFFFFFFu);      /* bus 5 map fails */
    CHECK(ops.read(ops.ctx, ad(0, 5, 0, 0), 0, 1) == 0xFFu);
    ops.write(ops.ctx, ad(0, 5, 0, 0), 0, 4, 0);                        /* dropped */
    CHECK(ops.read(ops.ctx, ad(0, 2, 0, 0), 0, 4) == 0xCAFEF00Du);      /* bus 2 still fine */
    mm_fail_phys = ~0ull;
    CHECK(ops.read(ops.ctx, ad(0, 5, 0, 0), 0, 4) == 0xBEEF0005u);      /* retried, now works */
    ax_pci_ecam_shutdown();
    CHECK(mm_live == 0);
    memset(ecam_buf, 0, 8u << 20);
}

/* whatever the table says, the backend must never map physical address 0 */
static void t_never_phys0(void)
{
    struct ax_pci_ops ops;
    static const struct ent wrap[] = { {0xFFFFFFFFFFF00000ull, 0, 1, 1} };
    build(2, 1, wrap);
    mm_calls = 0; mm_last_phys = ~0ull;
    CHECK(ax_pci_ecam_init_rsdp(P(0), &ops) == AX_MCFG_E_NOMCFG);
    CHECK(ax_mcfg_find(0, 1) == -1);
    CHECK(mm_calls == 0 && mm_last_phys != 0);
}

int main(void)
{
    printf("MOCK test: pci_mcfg.c + pci_ecam.c (hand-built tables in a fake physical arena, plain memory as ECAM)\n");
    ecam_buf = calloc(ECAM_BUSES, 1 << 20);
    t_parse(); t_math(); t_malformed(); t_fuzz(); t_access(); t_start_bus(); t_partial_map_failure(); t_never_phys0();
    printf("%d checks, %d failed\n", checks, fails);
    free(ecam_buf);
    return fails != 0;
}
