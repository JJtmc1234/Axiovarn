/* SPDX-License-Identifier: MIT */
/* MOCK host test for kernel/acpi/acpi_tables.c (L01-W03). Hand-built RSDP/XSDT/RSDT/tables in a fake
 * physical arena. The mock mapper returns exact-size heap COPIES, so ASAN catches any read past the
 * length the finder asked for, and it tracks live mappings and the (pointer, length) pairs so unmap
 * accounting is checked. No real firmware tables, no real ax_phys_map_ro mapper. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ax/boot.h>
#include "../../../kernel/acpi/acpi_tables.h"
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

/* ---- mock memory ---- */
#define ARENA_BASE 0x100000ull
#define ARENA_SZ   0x10000
static u8 arena[ARENA_SZ];
#define MAXLIVE 16
static struct { const void *p; size_t len; } live[MAXLIVE];
static int flip_len_on_full;   /* mock: the full mapping of a table shows a different length than its header did */
static int nlive, peak_live, map_calls, fail_at = -1, bad_unmap, unmap_calls, max_live = 1000, limit_hits;
static u64 fail_phys = ~0ull, worst_end;      /* worst_end: highest phys+len any map call asked for */
static const void *mock_map(u64 phys, size_t len, void *ctx)
{
    (void)ctx;
    int call = map_calls++;
    if (phys + len < phys) worst_end = ~0ull;                    /* a wrapping request */
    else if (phys + len > worst_end) worst_end = phys + len;
    if (call == fail_at || phys == fail_phys) return NULL;
    if (nlive >= max_live) { limit_hits++; return NULL; }       /* like mmio.c: the 65th LIVE mapping fails */
    if (phys < ARENA_BASE || len == 0 || phys + len < phys || phys + len > ARENA_BASE + ARENA_SZ) return NULL;
    void *c = malloc(len);
    memcpy(c, arena + (phys - ARENA_BASE), len);
    if (flip_len_on_full && len > 36 && !memcmp(c, "MCFG", 4)) {          /* length byte flips, checksum compensated */
        u8 *b = c; u8 old = b[4]; b[4] ^= 0x01; b[9] = (u8)(b[9] + old - b[4]);
    }
    if (nlive < MAXLIVE) { live[nlive].p = c; live[nlive].len = len; }
    nlive++;
    if (nlive > peak_live) peak_live = nlive;
    return c;
}
static void mock_unmap(const void *v, size_t len, void *ctx)
{
    (void)ctx;
    unmap_calls++;
    for (int i = 0; i < nlive && i < MAXLIVE; i++)
        if (live[i].p == v) {
            if (live[i].len != len) bad_unmap++;          /* unmapped with a different length than mapped */
            live[i] = live[nlive - 1 < MAXLIVE ? nlive - 1 : 0];
            nlive--;
            free((void *)v);
            return;
        }
    bad_unmap++;                                            /* unmap of something never mapped */
}
static const struct ax_acpi_mem mem = { mock_map, mock_unmap, 0, 0 };
static void reset_counters(void) { nlive = peak_live = map_calls = unmap_calls = bad_unmap = limit_hits = 0; fail_at = -1; fail_phys = ~0ull; max_live = 1000; }

/* kernel wrapper hooks */
static u64 mock_rsdp, mock_hhdm;
static struct ax_memmap_entry mock_mm[4]; static size_t mock_mm_n;
const void *ax_phys_map_ro(uint64_t phys, size_t len) { return mock_map(phys, len, 0); }
void ax_phys_unmap_ro(const void *v, size_t len) { mock_unmap(v, len, 0); }
void *ax_mmio_map(uint64_t p, size_t l) { (void)p; (void)l; return NULL; }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; b.rsdp_phys = mock_rsdp; b.hhdm_offset = mock_hhdm; return &b; }
size_t ax_boot_memmap_count(void) { return mock_mm_n; }
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { return i < mock_mm_n ? &mock_mm[i] : NULL; }
size_t ax_boot_memmap_dropped(void) { return 0; }
static int printk_calls;
void printk(const char *f, ...) { (void)f; printk_calls++; }

/* ---- table builders ---- */
static void put32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put64(u8 *p, u64 v) { put32(p, v); put32(p + 4, v >> 32); }
static void fix(u8 *t, u32 len, u32 at) { u8 s = 0; t[at] = 0; for (u32 i = 0; i < len; i++) s += t[i]; t[at] = -s; }
#define P(off) (ARENA_BASE + (off))
#define A(off) (arena + (off))
#define RSDP 0x0
#define XSDT 0x100
#define RSDT 0x800
#define TBL(k) (0x1000 + (k) * 0x100)

/* a table at arena offset off: signature, total length, tag byte in the payload */
static void table(u32 off, const char *sig, u32 len, u8 tag)
{
    memset(A(off), tag, len); memcpy(A(off), sig, 4); put32(A(off) + 4, len); A(off)[8] = 1;
    fix(A(off), len, 9);
}
/* root tables listing the arena offsets in e[] (n entries), both XSDT and RSDT */
static void roots(int rev, const u32 *e, int n)
{
    u32 xl = 36 + 8 * n, rl = 36 + 4 * n;
    memset(A(XSDT), 0, xl); memcpy(A(XSDT), "XSDT", 4); put32(A(XSDT) + 4, xl); A(XSDT)[8] = 1;
    memset(A(RSDT), 0, rl); memcpy(A(RSDT), "RSDT", 4); put32(A(RSDT) + 4, rl); A(RSDT)[8] = 1;
    for (int i = 0; i < n; i++) {
        put64(A(XSDT) + 36 + 8 * i, e[i] ? P(e[i]) : 0);
        put32(A(RSDT) + 36 + 4 * i, e[i] ? (u32)P(e[i]) : 0);
    }
    fix(A(XSDT), xl, 9); fix(A(RSDT), rl, 9);
    memset(A(RSDP), 0, 64); memcpy(A(RSDP), "RSD PTR ", 8); memcpy(A(RSDP) + 9, "AXVTST", 6); A(RSDP)[15] = rev;
    put32(A(RSDP) + 16, P(RSDT)); fix(A(RSDP), 20, 8);
    if (rev >= 2) { put32(A(RSDP) + 20, 36); put64(A(RSDP) + 24, P(XSDT)); fix(A(RSDP), 36, 32); }
}
static void std(int rev)      /* FACP, APIC, MCFG, HPET */
{
    memset(arena, 0, sizeof arena);
    table(TBL(0), "FACP", 244, 0x10); table(TBL(1), "APIC", 80, 0x20);
    table(TBL(2), "MCFG", 60, 0x30);  table(TBL(3), "HPET", 56, 0x40);
    u32 e[] = { TBL(0), TBL(1), TBL(2), TBL(3) };
    roots(rev, e, 4);
}
static int last_err;
static const u8 *find(const char *sig, unsigned idx) { return ax_acpi_find_table_in(&mem, P(RSDP), sig, idx, &last_err); }
static void done(const u8 *t) { ax_acpi_put_table_in(&mem, t); }
static void clean(const char *what)       /* after every scenario: nothing mapped, no bad unmap */
{
    if (nlive != 0 || bad_unmap != 0) { fails++; printf("FAIL %s: live=%d bad_unmap=%d\n", what, nlive, bad_unmap); }
    checks++;
    reset_counters();
}
static void expect_null(const char *what, const char *sig, unsigned idx)
{
    const u8 *t = find(sig, idx);
    if (t) { fails++; printf("FAIL %s: expected NULL\n", what); done(t); }
    checks++;
    clean(what);
}

static void t_happy(void)
{
    for (int rev = 0; rev <= 2; rev += 2) {
        std(rev); reset_counters();
        const u8 *t = find("APIC", 0);
        CHECK(t && !memcmp(t, "APIC", 4) && ax_acpi_table_len(t) == 80 && t[20] == 0x20);
        CHECK(nlive == 1);                                  /* only the returned table is still mapped */
        CHECK(peak_live <= 2);                                  /* root + one candidate, never more */
        done(t); CHECK(nlive == 0 && bad_unmap == 0);
        t = find("MCFG", 0); CHECK(t && ax_acpi_table_len(t) == 60); done(t);
        t = find("FACP", 0); CHECK(t && ax_acpi_table_len(t) == 244); done(t);
        t = find("HPET", 0); CHECK(t && t[20] == 0x40); done(t);
        clean("happy");
    }
    ax_acpi_put_table_in(&mem, NULL); ax_acpi_put_table_in(NULL, NULL);     /* no-ops */
    CHECK(bad_unmap == 0);
    const u8 sig5[5] = { 'A', 'P', 'I', 'C', 'X' };        /* sig need not be NUL terminated: only 4 chars read */
    std(2); const u8 *t = find((const char *)sig5, 0); CHECK(t != NULL); done(t); clean("sig");
}

static void t_root_fallback(void)
{
    std(0);        const u8 *t = find("MCFG", 0); CHECK(t && t[20] == 0x30); done(t); clean("rev0");
    std(2); put64(A(RSDP) + 24, 0); fix(A(RSDP), 36, 32);
                   t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("xsdt addr 0");
    std(2); A(XSDT)[9] ^= 1;
                   t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("xsdt bad checksum -> rsdt");
    std(2); memcpy(A(XSDT), "XSDX", 4); fix(A(XSDT), 36 + 32, 9);
                   t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("xsdt bad sig -> rsdt");
    std(2); put64(A(RSDP) + 24, P(0xF000)); fix(A(RSDP), 36, 32);                                 /* xsdt points at zeroes */
                   t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("xsdt garbage -> rsdt");
    std(2); A(XSDT)[9] ^= 1; A(RSDT)[9] ^= 1; expect_null("both roots bad", "MCFG", 0);
    std(0); put32(A(RSDP) + 16, 0); fix(A(RSDP), 20, 8); expect_null("rev0 rsdt 0", "MCFG", 0);
}

static void t_idx(void)
{
    memset(arena, 0, sizeof arena);
    table(TBL(0), "MCFG", 60, 0xA1); table(TBL(1), "FACP", 60, 0x01); table(TBL(2), "MCFG", 60, 0xA2);
    table(TBL(3), "MCFG", 60, 0xA3);
    u32 e[] = { TBL(0), TBL(1), TBL(2), TBL(3) };
    roots(2, e, 4);
    const u8 *t;
    t = find("MCFG", 0); CHECK(t && t[20] == 0xA1); done(t);
    t = find("MCFG", 1); CHECK(t && t[20] == 0xA2); done(t);
    t = find("MCFG", 2); CHECK(t && t[20] == 0xA3); done(t);
    clean("idx");
    expect_null("idx 3 beyond count", "MCFG", 3);
    expect_null("idx huge", "MCFG", 0xFFFFFFFFu);
    A(TBL(0))[9] ^= 1;                                       /* first MCFG now invalid: skipped, not counted */
    t = find("MCFG", 0); CHECK(t && t[20] == 0xA2); done(t);
    t = find("MCFG", 1); CHECK(t && t[20] == 0xA3); done(t);
    clean("idx skips invalid");
    expect_null("idx 2 after skip", "MCFG", 2);
    expect_null("absent sig", "SRAT", 0);
    expect_null("lowercase sig", "mcfg", 0);
    CHECK(ax_acpi_find_table_in(&mem, P(RSDP), NULL, 0, NULL) == NULL);
    CHECK(ax_acpi_find_table_in(NULL, P(RSDP), "MCFG", 0, NULL) == NULL);
    CHECK(ax_acpi_find_table_in(&mem, 0, "MCFG", 0, &last_err) == NULL && last_err == AX_ACPI_E_NORSDP && ax_acpi_find_table_in(&mem, 0, "MCFG", 0, NULL) == NULL);
    clean("null args");
}

static void t_bad_tables(void)
{
    std(2); A(TBL(2))[9] ^= 1;                               expect_null("target checksum", "MCFG", 0);
    std(2); A(TBL(2))[30] ^= 1;                              expect_null("target payload corrupt", "MCFG", 0);
    std(2); A(RSDP)[0] = 'X';                                expect_null("rsdp sig", "MCFG", 0);
    std(2); A(RSDP)[8] ^= 1;                                 expect_null("rsdp checksum", "MCFG", 0);
    std(2); A(RSDP)[32] ^= 1;                                expect_null("rsdp ext checksum", "MCFG", 0);
    std(2); put32(A(RSDP) + 20, 0xFFFFFFFFu); fix(A(RSDP), 36, 32); expect_null("rsdp len huge", "MCFG", 0);
    std(2); put32(A(RSDP) + 20, 20);          fix(A(RSDP), 36, 32); expect_null("rsdp len short", "MCFG", 0);
    std(2); put32(A(TBL(2)) + 4, 20);                        expect_null("table len < header", "MCFG", 0);
    std(2); put32(A(TBL(2)) + 4, 0xFFFFFFFFu);               expect_null("table len 4 GiB", "MCFG", 0);
    std(2); put32(A(TBL(2)) + 4, ACPI_MAX_TABLE_LEN + 1);    expect_null("table len > cap", "MCFG", 0);
    std(2); put32(A(TBL(2)) + 4, 0x20000);                   expect_null("table len past arena", "MCFG", 0);
    std(2); put32(A(XSDT) + 4, 10); put32(A(RSDT) + 4, 10);  expect_null("root len < header", "MCFG", 0);
    std(2); put32(A(XSDT) + 4, 0xFFFFFFFFu); put32(A(RSDT) + 4, 0xFFFFFFFFu); expect_null("root len huge", "MCFG", 0);
    std(2); put32(A(XSDT) + 4, 36 + 8 * 40); put32(A(RSDT) + 4, 36 + 4 * 40);   /* claims more entries than listed: zero tail */
    fix(A(XSDT), 36 + 8 * 40, 9); fix(A(RSDT), 36 + 4 * 40, 9);
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); clean("root claims extra (zero) entries"); }
    std(2); put32(A(XSDT) + 4, 36 + 8 * 3 + 5); fix(A(XSDT), 36 + 8 * 3 + 5, 9);   /* partial trailing entry ignored */
    { const u8 *t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("partial trailing entry"); }
    expect_null("partial trailing entry hides 4th table", "HPET", 0);
    std(2); table(TBL(2), "MCFG", 36, 0);                    /* header-only table is valid */
    { const u8 *t = find("MCFG", 0); CHECK(t && ax_acpi_table_len(t) == 36); done(t); clean("header-only table"); }
}

static void t_hostile_addresses(void)
{
    std(2); put64(A(XSDT) + 36 + 8 * 2, 0);                   /* entry 0: skipped */
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); clean("zero entry skipped"); }
    std(2); put64(A(XSDT) + 36 + 8 * 2, 0xFFFFFFFFFFFFFFF0ull); fix(A(XSDT), 36 + 32, 9);
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); clean("wrapping entry skipped"); }
    std(2); put64(A(XSDT) + 36 + 8 * 2, 1ull << 52); fix(A(XSDT), 36 + 32, 9);
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); clean("entry >= 2^52 skipped"); }
    /* entry starts below 2^52 but its header would end above it: must be refused BEFORE calling the mapper */
    std(2); put64(A(XSDT) + 36 + 8 * 2, (1ull << 52) - 16); fix(A(XSDT), 36 + 32, 9);
    worst_end = 0;
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); CHECK(worst_end <= ACPI_PHYS_LIMIT); clean("entry straddling 2^52"); }
    std(2); put64(A(XSDT) + 36 + 8 * 2, 0x50000000ull); fix(A(XSDT), 36 + 32, 9);        /* unmappable entry */
    { const u8 *t = find("HPET", 0); CHECK(t != NULL); done(t); clean("unmappable entry skipped"); }
    std(2);
    CHECK(ax_acpi_find_table_in(&mem, 0xFFFFFFFFFFFFF000ull, "MCFG", 0, NULL) == NULL); clean("rsdp wraps");
    CHECK(ax_acpi_find_table_in(&mem, 0x50000000ull, "MCFG", 0, NULL) == NULL); clean("rsdp unmapped");
    CHECK(ax_acpi_find_table_in(&mem, P(ARENA_SZ - 8), "MCFG", 0, NULL) == NULL); clean("rsdp at arena end");
}

static void t_map_failures(void)
{
    std(2);
    int first_ok = 0, calls_total;
    reset_counters(); { const u8 *t = find("HPET", 0); done(t); } calls_total = map_calls; clean("count calls");
    for (int k = 0; k < calls_total + 2; k++) {
        reset_counters(); fail_at = k;
        const u8 *t = find("HPET", 0);
        if (t) { first_ok++; done(t); }
        CHECK(nlive == 0 && bad_unmap == 0);
    }
    printf("  map-failure sweep: %d call positions, %d still found a table via fallback or skipping\n", calls_total + 2, first_ok);
    reset_counters();
}

static void t_cap(void)
{
    memset(arena, 0, sizeof arena);
    u32 e[ACPI_MAX_ROOT_ENTRIES + 6];
    int n = ACPI_MAX_ROOT_ENTRIES + 6;
    for (int i = 0; i < n; i++) { e[i] = TBL(i); table(TBL(i), "MCFG", 40, i); }
    table(TBL(n - 1), "UNIQ", 40, 0x77);                       /* last of 70: beyond the cap */
    table(TBL(ACPI_MAX_ROOT_ENTRIES - 1), "LAST", 40, 0x66);  /* 64th entry: inside the cap */
    table(TBL(ACPI_MAX_ROOT_ENTRIES), "EDGE", 40, 0x65);      /* 65th entry: first one beyond the cap */
    roots(2, e, n);
    printk_calls = 0;
    const u8 *t = find("LAST", 0); CHECK(t && t[20] == 0x66); done(t);
    CHECK(printk_calls >= 1);                                   /* cap logged */
    t = find("MCFG", ACPI_MAX_ROOT_ENTRIES - 2); CHECK(t != NULL); done(t);     /* 63 MCFG + LAST = 64 entries */
    clean("cap");
    expect_null("MCFG idx 63 does not exist (entry 64 is LAST)", "MCFG", ACPI_MAX_ROOT_ENTRIES - 1);
    expect_null("table beyond the cap is invisible (documented)", "UNIQ", 0);
    expect_null("the 65th root entry is already beyond the cap", "EDGE", 0);
}

/* boundary: exactly 64 and exactly 65 root entries (a cap check written as "n > 65" would still pass 70) */
static void t_cap_boundary(void)
{
    const int cap = (int)ACPI_MAX_ROOT_ENTRIES;
    for (int n = cap; n <= cap + 1; n++) {
        memset(arena, 0, sizeof arena);
        u32 e[ACPI_MAX_ROOT_ENTRIES + 1];
        for (int i = 0; i < n; i++) { e[i] = TBL(i); table(TBL(i), "FILL", 40, i); }
        table(TBL(n - 1), "ENDT", 40, 0x42);                    /* the very last listed entry */
        roots(2, e, n);
        const u8 *t = find("ENDT", 0);
        if (n == cap) CHECK(t != NULL);       /* 64th entry is searched */
        else CHECK(t == NULL);                                  /* 65th entry is not */
        done(t); clean("cap boundary");
    }
}

/* length seen in the header mapping must equal the length seen in the full mapping (exact unmap range) */
static void t_length_consistency(void)
{
    std(2); reset_counters(); flip_len_on_full = 1;
    const u8 *t = find("MCFG", 0);
    CHECK(t == NULL && last_err == AX_ACPI_E_INVALID);
    flip_len_on_full = 0;
    clean("length changed between header and full mapping");
    t = find("MCFG", 0); CHECK(t != NULL); done(t); clean("length consistent");
}

static void t_wrapper(void)
{
    std(2); reset_counters(); mock_rsdp = P(RSDP);
    const u8 *t = ax_acpi_find_table("APIC", 0);
    CHECK(t && ax_acpi_table_len(t) == 80 && nlive == 1);
    ax_acpi_put_table(t); CHECK(nlive == 0 && bad_unmap == 0);
    mock_rsdp = 0; CHECK(ax_acpi_find_table("APIC", 0) == NULL);
    mock_rsdp = P(RSDP); CHECK(ax_acpi_find_table("APIC", 1) == NULL);
    ax_acpi_put_table(NULL);
    clean("wrapper");
}

/* error reasons */
static void t_err(void)
{
    const u8 *t;
    std(2); t = find("HPET", 0); CHECK(t && last_err == AX_ACPI_OK); done(t);
    t = find("HPET", 1); CHECK(!t && last_err == AX_ACPI_E_NOTFOUND);
    t = find("SRAT", 0); CHECK(!t && last_err == AX_ACPI_E_NOTFOUND);
    std(2); A(TBL(3))[9] ^= 1; t = find("HPET", 0); CHECK(!t && last_err == AX_ACPI_E_INVALID);       /* named but bad */
    std(2); A(RSDP)[8] ^= 1; t = find("HPET", 0); CHECK(!t && last_err == AX_ACPI_E_RSDP);
    std(2); A(RSDP)[32] ^= 1; t = find("HPET", 0); CHECK(!t && last_err == AX_ACPI_E_RSDP);
    std(2); A(XSDT)[9] ^= 1; A(RSDT)[9] ^= 1; t = find("HPET", 0); CHECK(!t && last_err == AX_ACPI_E_NOROOT);
    t = ax_acpi_find_table_in(&mem, 0x50000000ull, "HPET", 0, &last_err); CHECK(!t && last_err == AX_ACPI_E_MAP);
    t = ax_acpi_find_table_in(&mem, 0, "HPET", 0, &last_err); CHECK(!t && last_err == AX_ACPI_E_NORSDP);
    t = ax_acpi_find_table_in(&mem, P(RSDP), 0, 0, &last_err); CHECK(!t && last_err == AX_ACPI_E_ARGS);
    clean("err");
}

/* mmio.c allows 64 LIVE mappings: the finder must hold at most root + one candidate, never one per root entry */
static void t_live_limit(void)
{
    memset(arena, 0, sizeof arena);
    u32 e[200];
    for (int i = 0; i < 200; i++) { e[i] = 0x1000 + (i % 100) * 0x80; }
    for (int i = 0; i < 100; i++) table(0x1000 + i * 0x80, "TST1", 40, i);
    table(0x1000 + 63 * 0x80, "WANT", 40, 0x5A);
    roots(2, e, 200);
    static const int lims[] = { 2, 3, 64 };
    for (unsigned li = 0; li < 3; li++) {
        int lim = lims[li];
        reset_counters(); max_live = lim; printk_calls = 0;
        const u8 *t = find("WANT", 0);
        CHECK(t && t[20] == 0x5A);
        CHECK(limit_hits == 0);
        CHECK(printk_calls >= 1);                            /* 200 entries: cap logged */
        done(t);
        clean("live limit");
    }
    reset_counters(); max_live = 2;
    const u8 *t = find("NONE", 0); CHECK(!t && last_err == AX_ACPI_E_NOTFOUND && limit_hits == 0 && peak_live <= 2);
    clean("live limit, not found");
}

/* kernel wrapper with the HHDM fallback and the memmap coverage rule */
static void t_hhdm(void)
{
    const struct ax_acpi_mem *h = ax_acpi_hhdm_mem();
    std(2);
    mock_hhdm = (u64)(uintptr_t)arena - ARENA_BASE;
    mock_mm_n = 1; mock_mm[0].base = ARENA_BASE; mock_mm[0].length = ARENA_SZ; mock_mm[0].type = AX_MEM_ACPI_RECLAIMABLE;
    const u8 *t = ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, &last_err);
    CHECK(t && last_err == AX_ACPI_OK && t == arena + TBL(2));            /* a direct HHDM pointer, nothing copied */
    ax_acpi_put_table_in(h, t);
    int types[] = { AX_MEM_USABLE, AX_MEM_ACPI_NVS, AX_MEM_BOOTLOADER_RECLAIMABLE, AX_MEM_KERNEL_AND_MODULES };
    for (unsigned i = 0; i < 4; i++) {
        mock_mm[0].type = types[i];
        CHECK(ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL) != NULL);
    }
    int bad_types[] = { AX_MEM_RESERVED, AX_MEM_BAD, AX_MEM_FRAMEBUFFER, AX_MEM_RESERVED_MAPPED, AX_MEM_UNKNOWN };
    for (unsigned i = 0; i < 5; i++) {
        mock_mm[0].type = bad_types[i];
        CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, &last_err) && last_err == AX_ACPI_E_MAP);
    }
    mock_mm[0].type = AX_MEM_ACPI_RECLAIMABLE;
    mock_mm[0].length = TBL(2) + 10;                                      /* map ends inside the MCFG: not covered */
    CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL));
    mock_mm[0].length = ARENA_SZ; mock_mm_n = 0;                          /* no memmap at all */
    CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, &last_err) && last_err == AX_ACPI_E_MAP);
    mock_mm_n = 2;                                                        /* RSDP in one region, the tables in another: still found */
    mock_mm[0].base = ARENA_BASE; mock_mm[0].length = 0x800; mock_mm[0].type = AX_MEM_ACPI_RECLAIMABLE;
    mock_mm[1].base = ARENA_BASE + 0x800; mock_mm[1].length = ARENA_SZ - 0x800; mock_mm[1].type = AX_MEM_ACPI_NVS;
    CHECK(ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL) != NULL);
    mock_mm[0].length = 0x100;                                            /* XSDT straddles... root region split: RSDP only covered */
    mock_mm[1].base = ARENA_BASE + 0x100; mock_mm[1].length = ARENA_SZ - 0x100;
    CHECK(ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL) != NULL);
    mock_mm[0].length = 0x20;                                             /* RSDP (36 bytes) straddles two entries: not covered */
    mock_mm[1].base = ARENA_BASE + 0x20; mock_mm[1].length = ARENA_SZ - 0x20;
    CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, &last_err) && last_err == AX_ACPI_E_MAP);
    mock_mm[0].base = 0xFFFFFFFFFFFFF000ull; mock_mm[0].length = 0x2000; mock_mm_n = 1;  /* wrapping memmap entry */
    CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL));
    mock_hhdm = 0; mock_mm_n = 1; mock_mm[0].base = ARENA_BASE; mock_mm[0].length = ARENA_SZ;   /* no HHDM from the bootloader */
    CHECK(!ax_acpi_find_table_in(h, P(RSDP), "MCFG", 0, NULL));
    mock_mm_n = 0; mock_hhdm = 0;
    clean("hhdm");
}

static void t_kernel_cap(void)                              /* kernel bindings cap tables at 1 MiB, the core allows 16 MiB */
{
    CHECK(ax_acpi_mmio_mem()->max_table_len == ACPI_KERNEL_MAX_TABLE_LEN);
    CHECK(ax_acpi_hhdm_mem()->max_table_len == ACPI_KERNEL_MAX_TABLE_LEN);
    std(2); put32(A(TBL(2)) + 4, 0x20000); fix(A(TBL(2)), 60, 9);          /* length 128 KiB: only the 1 MiB check applies... arena too small */
    static const struct ax_acpi_mem tiny = { mock_map, mock_unmap, 0, 64 };
    std(2); table(TBL(2), "MCFG", 100, 0x31);                             /* fits the arena, above the 64 byte cap */
    CHECK(!ax_acpi_find_table_in(&tiny, P(RSDP), "MCFG", 0, &last_err) && last_err == AX_ACPI_E_INVALID);
    CHECK(ax_acpi_find_table_in(&mem, P(RSDP), "MCFG", 0, NULL) != NULL);   /* same table, default cap: found */
    while (nlive) { const void *p = live[0].p; size_t l = live[0].len; mock_unmap(p, l, 0); }
    reset_counters();
    CHECK(!ax_acpi_find_table_in(&tiny, P(RSDP), "MCFG", 0, NULL));        /* above a per-ops cap of 64 bytes */
    reset_counters();
    std(2);
    CHECK(ax_acpi_find_table_in(&tiny, P(RSDP), "MCFG", 0, NULL) != NULL);  /* 60 bytes fits under 64 */
    while (nlive) { const void *p = live[0].p; size_t l = live[0].len; mock_unmap(p, l, 0); }
    reset_counters();
}

static void t_nounmap(void)                                      /* unmap == NULL is allowed */
{
    static const struct ax_acpi_mem nm = { mock_map, NULL, 0, 0 };
    std(2); reset_counters();
    const u8 *t = ax_acpi_find_table_in(&nm, P(RSDP), "MCFG", 0, NULL);
    CHECK(t != NULL && unmap_calls == 0);
    ax_acpi_put_table_in(&nm, t);
    while (nlive) { const void *p = live[0].p; size_t l = live[0].len; mock_unmap(p, l, 0); }   /* test cleanup only */
    reset_counters();
}

static void t_fuzz(void)
{
    unsigned seed = 4242; srand(seed);
    printf("fuzz seed %u iterations 20000\n", seed);
    for (int it = 0; it < 20000; it++) {
        std(rand() & 1 ? 2 : 0);
        for (int f = 1 + rand() % 6; f--; ) A((rand() & 1) ? rand() % 0x500 : 0x800 + rand() % 0x40)[0] = rand();
        if (rand() & 1) fix(A(RSDP), 20, 8);
        reset_counters();
        static const char *sigs[] = { "FACP", "APIC", "MCFG", "HPET", "XSDT", "RSDT" };
        const u8 *t = find(sigs[rand() % 6], rand() % 3);
        if (t) {
            u32 l = ax_acpi_table_len(t);
            u8 s = 0; for (u32 i = 0; i < l; i++) s += t[i];
            if (l < 36 || l > ACPI_MAX_TABLE_LEN || s != 0 || nlive != 1) { CHECK(0); }
            done(t);
        }
        if (nlive || bad_unmap) { CHECK(0); nlive = 0; }
        if (worst_end > ACPI_PHYS_LIMIT) { CHECK(0); worst_end = 0; }
    }
    CHECK(1);
    reset_counters();
}

int main(void)
{
    printf("MOCK test: kernel/acpi/acpi_tables.c (hand-built tables in a fake physical arena, not real firmware)\n");
    t_happy(); t_root_fallback(); t_idx(); t_bad_tables(); t_hostile_addresses(); t_map_failures();
    t_cap(); t_cap_boundary(); t_length_consistency(); t_wrapper(); t_err(); t_live_limit(); t_hhdm(); t_kernel_cap(); t_nounmap(); t_fuzz();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
