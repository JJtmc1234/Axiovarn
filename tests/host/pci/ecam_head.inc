// SPDX-License-Identifier: MIT
/* Taken from the L01-W12 review reproducers; include path adjusted. */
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
