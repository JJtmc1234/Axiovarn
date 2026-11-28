/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/acpi/acpi_fadt.c kernel/acpi/acpi_tables.c */
/* AXFLAGS: -DAX_FADT_NO_KERNEL -Ikernel/acpi */
/* MOCK host test for kernel/acpi/acpi_fadt.c (T031 slice A, L01-W01). Synthetic FADT/DSDT/RSDP/XSDT built
 * by hand from the ACPI spec offsets (not by the code under test). The parsers get exact-size heap copies so
 * ASan catches reads past the length given. No firmware tables, no real mapper. */
#include <sys/prctl.h>
/* Core dumps must never happen: dumpable off before main (execve resets it, ulimit alone is not enough). */
__attribute__((constructor)) static void axt_nodump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ax/boot.h>
#include "../../../kernel/acpi/acpi_fadt.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void w16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void w32(u8 *p, u32 v) { w16(p, (u16)v); w16(p + 2, (u16)(v >> 16)); }
static void w64(u8 *p, u64 v) { w32(p, (u32)v); w32(p + 4, (u32)(v >> 32)); }
static void fix_sum(u8 *t, u32 len) { t[9] = 0; u8 s = 0; for (u32 i = 0; i < len; i++) s = (u8)(s + t[i]); t[9] = (u8)(0 - s); }

/* stubs for the finder's kernel binding (not used here: the mock memory is injected) */
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
size_t ax_boot_memmap_count(void) { return 0; }
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { (void)i; return NULL; }
size_t ax_boot_memmap_dropped(void) { return 0; }
void printk(const char *f, ...) { (void)f; }

/* ---- FADT builder ---- */
#define FB 300
static u32 mk_fadt(u8 *t, u32 len, u8 rev)
{
    memset(t, 0, FB);
    memcpy(t, "FACP", 4); w32(t + 4, len); t[8] = rev; memcpy(t + 10, "AXTEST", 6);
    w32(t + 40, 0x7000);                    /* DSDT */
    w16(t + 46, 9);                         /* SCI_INT */
    w32(t + 48, 0xB2); t[52] = 0xA0; t[53] = 0xA1;
    w32(t + 56, 0x600); w32(t + 60, 0); w32(t + 64, 0x604); w32(t + 68, 0);
    t[88] = 4; t[89] = 2;
    w32(t + 112, (1u << 10));               /* RESET_REG_SUP */
    if (len >= 129) { t[116] = 1; t[117] = 8; w64(t + 120, 0xCF9); t[128] = 0x0E; }
    fix_sum(t, len);
    return len;
}
static int parse_copy(const u8 *t, u32 n, struct ax_fadt_info *o)    /* exact-size heap copy */
{
    u8 *c = malloc(n ? n : 1); memcpy(c, t, n);
    int r = ax_fadt_parse(c, n, o); free(c); return r;
}

static void test_fadt(void)
{
    u8 t[FB]; struct ax_fadt_info i;
    mk_fadt(t, 244, 5);
    CHECK(parse_copy(t, 244, &i) == AX_FADT_OK);
    CHECK(i.revision == 5 && i.length == 244 && i.sci_int == 9);
    CHECK(i.smi_cmd == 0xB2 && i.acpi_enable == 0xA0 && i.acpi_disable == 0xA1);
    CHECK(i.pm1a_evt_blk == 0x600 && i.pm1b_evt_blk == 0 && i.pm1a_cnt_blk == 0x604 && i.pm1b_cnt_blk == 0);
    CHECK(i.pm1_evt_len == 4 && i.pm1_cnt_len == 2 && !i.hw_reduced);
    CHECK(i.reset_supported && i.reset_reg.space_id == 1 && i.reset_reg.address == 0xCF9 && i.reset_value == 0x0E);
    CHECK(i.dsdt_phys == 0x7000);

    /* PM1b, odd values on distinct fields so offset mix-ups show */
    mk_fadt(t, 244, 5); w32(t + 60, 0x610); w32(t + 68, 0x614); w32(t + 56, 0x620); w32(t + 64, 0x624); fix_sum(t, 244);
    CHECK(parse_copy(t, 244, &i) == 0 && i.pm1b_evt_blk == 0x610 && i.pm1b_cnt_blk == 0x614 &&
          i.pm1a_evt_blk == 0x620 && i.pm1a_cnt_blk == 0x624);

    /* X_ I/O GAS wins over legacy; X_DSDT wins over DSDT */
    mk_fadt(t, 244, 5); t[172] = 1; w64(t + 176, 0x704); t[148] = 1; w64(t + 152, 0x700); w64(t + 140, 0x123456789ull); fix_sum(t, 244);
    CHECK(parse_copy(t, 244, &i) == 0 && i.pm1a_cnt_blk == 0x704 && i.pm1a_evt_blk == 0x700 && i.dsdt_phys == 0x123456789ull);
    /* X_ in memory space (2 = PCI cfg here, 0 = memory) is ignored, legacy used */
    mk_fadt(t, 244, 5); t[172] = 0; w64(t + 176, 0x800); fix_sum(t, 244);          /* small address, but memory space: not a port */
    CHECK(parse_copy(t, 244, &i) == 0 && i.pm1a_cnt_blk == 0x604);
    /* X_ I/O but above 0xFFFF is ignored, legacy used (does not make the parse fail) */
    mk_fadt(t, 244, 5); t[172] = 1; w64(t + 176, 0x10000); fix_sum(t, 244);
    CHECK(parse_copy(t, 244, &i) == 0 && i.pm1a_cnt_blk == 0x604);

    /* revision 1: 116 bytes, no reset reg and no X_ fields */
    mk_fadt(t, 116, 1);
    CHECK(parse_copy(t, 116, &i) == 0 && !i.reset_supported && i.pm1a_cnt_blk == 0x604 && i.dsdt_phys == 0x7000);

    /* hw-reduced: no PM1 ports, parse ok */
    mk_fadt(t, 244, 5); w32(t + 56, 0); w32(t + 64, 0); t[88] = 0; t[89] = 0; w32(t + 48, 0); w32(t + 112, (1u << 20)); fix_sum(t, 244);
    CHECK(parse_copy(t, 244, &i) == 0 && i.hw_reduced && !i.reset_supported && i.pm1a_cnt_blk == 0 && i.smi_cmd == 0);

    /* RESET_REG_SUP clear: not supported although the GAS is filled */
    mk_fadt(t, 244, 5); w32(t + 112, 0); fix_sum(t, 244);
    CHECK(parse_copy(t, 244, &i) == 0 && !i.reset_supported);
    /* bad reset GAS: space 3, width 32, address 0, I/O address > 0xFFFF */
    mk_fadt(t, 244, 5); t[116] = 3; fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == 0 && !i.reset_supported);
    mk_fadt(t, 244, 5); t[117] = 32; fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == 0 && !i.reset_supported);
    mk_fadt(t, 244, 5); w64(t + 120, 0); fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == 0 && !i.reset_supported);
    mk_fadt(t, 244, 5); w64(t + 120, 0x10CF9); fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == 0 && !i.reset_supported);
    mk_fadt(t, 244, 5); t[116] = 0; w64(t + 120, 0xFED00000ull); fix_sum(t, 244);       /* memory space reset ok */
    CHECK(parse_copy(t, 244, &i) == 0 && i.reset_supported && i.reset_reg.space_id == 0);

    /* rejects */
    mk_fadt(t, 244, 5);
    CHECK(parse_copy(t, 115, &i) == AX_FADT_E_SHORT);
    CHECK(parse_copy(t, 0, &i) == AX_FADT_E_SHORT);
    CHECK(parse_copy(t, 243, &i) == AX_FADT_E_LEN);            /* buffer shorter than the length field */
    CHECK(ax_fadt_parse(0, 244, &i) == AX_FADT_E_ARGS && ax_fadt_parse(t, 244, 0) == AX_FADT_E_ARGS);
    mk_fadt(t, 244, 5); t[0] = 'X'; fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_SIG);
    mk_fadt(t, 244, 5); w32(t + 4, 100); fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_SHORT);
    mk_fadt(t, 244, 5); w32(t + 4, 0xFFFFFFF0u); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_LEN);
    mk_fadt(t, 244, 5); t[100] ^= 1; CHECK(parse_copy(t, 244, &i) == AX_FADT_E_SUM);
    mk_fadt(t, 244, 5); w32(t + 64, 0x10000); fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_FIELD);
    mk_fadt(t, 244, 5); w32(t + 48, 0x10000); fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_FIELD);
    mk_fadt(t, 244, 5); t[89] = 1; fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_FIELD);
    mk_fadt(t, 244, 5); t[88] = 3; fix_sum(t, 244); CHECK(parse_copy(t, 244, &i) == AX_FADT_E_FIELD);
    /* checksum counts only the length field: junk after it does not matter */
    mk_fadt(t, 244, 5); t[250] = 0x55; CHECK(parse_copy(t, 260, &i) == 0);
    /* every truncation of a good table fails cleanly */
    mk_fadt(t, 244, 5);
    for (u32 n = 0; n < 244; n++) CHECK(parse_copy(t, n, &i) < 0);
}

/* ---- DSDT builder ---- */
static u32 mk_dsdt(u8 *t, const u8 *aml, u32 n)
{
    memset(t, 0, 36); memcpy(t, "DSDT", 4); w32(t + 4, 36 + n); t[8] = 2;
    memcpy(t + 36, aml, n); fix_sum(t, 36 + n);
    return 36 + n;
}
static int s5_copy(const u8 *t, u32 n, u8 *a, u8 *b) { u8 *c = malloc(n ? n : 1); memcpy(c, t, n); int r = ax_aml_find_s5(c, n, a, b); free(c); return r; }
static int s5_aml(const u8 *aml, u32 n, u8 *a, u8 *b)
{
    u8 t[512]; u32 tl = mk_dsdt(t, aml, n);
    return s5_copy(t, tl, a, b);
}

static void test_aml(void)
{
    u8 a = 0xEE, b = 0xEE;
    static const u8 typ[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x05, 0x0A,0x05, 0x00,0x00 };
    CHECK(s5_aml(typ, sizeof typ, &a, &b) == 0 && a == 5 && b == 5);
    static const u8 sep[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x07, 0x0A,0x03, 0x00,0x00 };   /* a != b */
    CHECK(s5_aml(sep, sizeof sep, &a, &b) == 0 && a == 7 && b == 3);
    static const u8 root[] = { 0x10,0x20,0x5C,0x00, 0x08,0x5C,'_','S','5','_', 0x12,0x04,0x02, 0x00,0x01 };   /* root prefix, Zero, One */
    CHECK(s5_aml(root, sizeof root, &a, &b) == 0 && a == 0 && b == 1);
    static const u8 wd[] = { 0x08,'_','S','5','_', 0x12,0x0A,0x04, 0x0B,0x02,0x00, 0x0C,0x04,0x00,0x00,0x00 };
    CHECK(s5_aml(wd, sizeof wd, &a, &b) == 0 && a == 2 && b == 4);
    /* 2 byte PkgLength: lead 0x47 (1 follow byte, low nibble 7), follow 0x00 -> length 7 counted from the lead:
     * lead+follow(2) + NumElements(1) + 0x0A 06 + 0x0A 01 (4) = 7. */
    static const u8 p2[] = { 0x08,'_','S','5','_', 0x12,0x47,0x00,0x02, 0x0A,0x06, 0x0A,0x01 };
    CHECK(s5_aml(p2, sizeof p2, &a, &b) == 0 && a == 6 && b == 1);

    /* a big DSDT with junk, then _S5_ near the end */
    { u8 aml[400]; memset(aml, 0xA5, sizeof aml); memcpy(aml + 300, typ, sizeof typ);
      u8 t[512]; u32 tl = mk_dsdt(t, aml, 330); CHECK(s5_copy(t, tl, &a, &b) == 0 && a == 5); }

    /* explicit rejects; outputs untouched */
    a = 0x11; b = 0x22;
    static const u8 big[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x08, 0x0A,0x00, 0x00,0x00 };    /* value 8 */
    CHECK(s5_aml(big, sizeof big, &a, &b) == AX_AML_E_MALFORMED && a == 0x11 && b == 0x22);
    static const u8 bigb[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x00, 0x0A,0x08, 0x00,0x00 };   /* second value 8 */
    CHECK(s5_aml(bigb, sizeof bigb, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 w300[] = { 0x08,'_','S','5','_', 0x12,0x0A,0x04, 0x0B,0x2C,0x01, 0x0A,0x00, 0x00,0x00 };   /* word 300 */
    CHECK(s5_aml(w300, sizeof w300, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 one[] = { 0x08,'_','S','5','_', 0x12,0x06,0x01, 0x0A,0x05, 0x0A,0x05, 0x00 };                        /* 1 element */
    CHECK(s5_aml(one, sizeof one, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 str[] = { 0x08,'_','S','5','_', 0x12,0x09,0x02, 0x0D,'x',0, 0x0A,0x05, 0x00 };           /* string element */
    CHECK(s5_aml(str, sizeof str, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 nop[] = { 0x0D,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x05, 0x0A,0x05 };                  /* not a NameOp */
    CHECK(s5_aml(nop, sizeof nop, &a, &b) == AX_AML_E_NOTFOUND);
    CHECK(s5_aml((const u8 *)"", 0, &a, &b) == AX_AML_E_NOTFOUND);
    static const u8 nm[] = { 0x08,'_','S','4','_', 0x12,0x06,0x02, 0x0A,0x05, 0x0A,0x05 };
    CHECK(s5_aml(nm, sizeof nm, &a, &b) == AX_AML_E_NOTFOUND && a == 0x11);
    static const u8 nopkg[] = { 0x08,'_','S','5','_', 0x0A,0x05, 0x0A,0x05, 0x00, 0x00 };                      /* name but not a package */
    CHECK(s5_aml(nopkg, sizeof nopkg, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 huge[] = { 0x08,'_','S','5','_', 0x12,0x3F,0x02, 0x0A,0x05, 0x0A,0x05 };                   /* PkgLength 63 > table */
    CHECK(s5_aml(huge, sizeof huge, &a, &b) == AX_AML_E_MALFORMED);
    static const u8 huge4[] = { 0x08,'_','S','5','_', 0x12,0xFF,0xFF,0xFF,0xFF,0x02, 0x0A,0x05, 0x0A,0x05 };   /* 4 follow bytes, ~2^28 */
    CHECK(s5_aml(huge4, sizeof huge4, &a, &b) == AX_AML_E_MALFORMED);
    /* first candidate bad, second good: second wins */
    static const u8 two2[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x09, 0x0A,0x00,
                               0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x03, 0x0A,0x04 };
    CHECK(s5_aml(two2, sizeof two2, &a, &b) == 0 && a == 3 && b == 4);
    a = 0x11; b = 0x22;
    /* truncated at every length, header length fixed up so only the AML is cut */
    for (u32 n = 0; n < 12; n++) {   /* the package ends at byte 12; the last two bytes of typ are padding */
        CHECK(s5_aml(typ, n, &a, &b) != 0 && a == 0x11 && b == 0x22);
    }
    /* header rejects */
    { u8 t[100]; u32 tl = mk_dsdt(t, typ, sizeof typ);
      CHECK(s5_copy(t, 20, &a, &b) < 0);
      CHECK(s5_copy(t, tl - 1, &a, &b) < 0);                  /* length field > buffer */
      t[0] = 'X'; fix_sum(t, tl); CHECK(s5_copy(t, tl, &a, &b) < 0);
      t[0] = 'D'; fix_sum(t, tl); t[40] ^= 1; CHECK(s5_copy(t, tl, &a, &b) < 0);           /* checksum */
      CHECK(ax_aml_find_s5(0, 50, &a, &b) == AX_AML_E_ARGS); }
}

/* ---- loader with a fake physical arena ---- */
#define AB 0x100000ull
#define AS 0x10000
static u8 arena[AS];
static int nlive, fail_phys_on;
static u64 fail_phys;
static const void *mmap_(u64 p, size_t n, void *c)
{
    (void)c;
    if (fail_phys_on && p == fail_phys) return 0;
    if (p < AB || n == 0 || p + n > AB + AS) return 0;
    void *v = malloc(n); memcpy(v, arena + (p - AB), n); nlive++; return v;
}
static void munmap_(const void *v, size_t n, void *c) { (void)n; (void)c; nlive--; free((void *)v); }
static const struct ax_acpi_mem mem = { mmap_, munmap_, 0, 0 };
#define P_RSDP 0x100000ull
#define P_XSDT 0x100100ull
#define P_FADT 0x100200ull
#define P_DSDT 0x100400ull

static void build_world(const u8 *aml, u32 n, u32 dsdt_len_override)
{
    memset(arena, 0, sizeof arena);
    u8 *r = arena;
    memcpy(r, "RSD PTR ", 8); r[15] = 2; w32(r + 16, 0); w32(r + 20, 36); w64(r + 24, P_XSDT);
    u8 s = 0; for (int i = 0; i < 20; i++) s = (u8)(s + r[i]); r[8] = (u8)(0 - s);
    s = 0; for (int i = 0; i < 36; i++) s = (u8)(s + r[i]); r[32] = (u8)(0 - s);
    u8 *x = arena + (P_XSDT - AB);
    memcpy(x, "XSDT", 4); w32(x + 4, 36 + 8); x[8] = 1; w64(x + 36, P_FADT); fix_sum(x, 44);
    u8 f[FB]; mk_fadt(f, 244, 5); w64(f + 140, P_DSDT); fix_sum(f, 244);
    memcpy(arena + (P_FADT - AB), f, 244);
    u8 d[600]; u32 dl = mk_dsdt(d, aml, n);
    if (dsdt_len_override) { w32(d + 4, dsdt_len_override); fix_sum(d, dl < dsdt_len_override ? dl : dsdt_len_override); }
    memcpy(arena + (P_DSDT - AB), d, dl);
}

static void test_load(void)
{
    static const u8 typ[] = { 0x08,'_','S','5','_', 0x12,0x06,0x02, 0x0A,0x05, 0x0A,0x04, 0x00,0x00 };
    struct ax_fadt_info i; nlive = 0;
    build_world(typ, sizeof typ, 0);
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0);
    CHECK(i.s5_status == AX_AML_OK && i.slp_typa == 5 && i.slp_typb == 4 && i.pm1a_cnt_blk == 0x604 && i.dsdt_phys == P_DSDT);
    CHECK(nlive == 0);
    /* DSDT cannot be mapped */
    fail_phys_on = 1; fail_phys = P_DSDT;
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0 && i.s5_status == AX_AML_E_DSDT && i.slp_typa == 0 && i.slp_typb == 0);
    CHECK(nlive == 0);
    fail_phys_on = 0;
    /* DSDT with no _S5_ */
    static const u8 none[] = { 0x08,'_','S','3','_', 0x12,0x06,0x02, 0x0A,0x05, 0x0A,0x04, 0x00,0x00 };
    build_world(none, sizeof none, 0);
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0 && i.s5_status == AX_AML_E_NOTFOUND && i.slp_typa == 0);
    /* DSDT with a huge length field: rejected, no huge mapping, FADT still returned */
    build_world(typ, sizeof typ, 0x7FFFFFF0u);
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0 && i.s5_status == AX_AML_E_DSDT && nlive == 0);
    /* DSDT length beyond the arena: unmappable */
    build_world(typ, sizeof typ, 0x20000);
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0 && i.s5_status == AX_AML_E_DSDT && nlive == 0);
    /* DSDT address 0 (neither pointer): no _S5_, not an error */
    build_world(typ, sizeof typ, 0);
    { u8 *f = arena + (P_FADT - AB); w64(f + 140, 0); w32(f + 40, 0); fix_sum(f, 244); }
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == 0 && i.s5_status == AX_AML_E_NOTFOUND && nlive == 0);
    /* no FADT in the XSDT */
    build_world(typ, sizeof typ, 0);
    { u8 *x = arena + (P_XSDT - AB); w32(x + 4, 36); fix_sum(x, 36); }
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == AX_FADT_E_NOFADT && nlive == 0);
    /* corrupt FADT (bad port) */
    build_world(typ, sizeof typ, 0);
    { u8 *f = arena + (P_FADT - AB); w32(f + 64, 0x20000); fix_sum(f, 244); }
    CHECK(ax_fadt_load_in(&mem, P_RSDP, &i) == AX_FADT_E_FIELD && nlive == 0);
    CHECK(ax_fadt_load_in(0, P_RSDP, &i) == AX_FADT_E_ARGS);
}

/* ---- fuzz (fixed seed, capped iterations): never crashes, outputs obey the contract ---- */
static u32 rs = 0x2468ACE1u;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void test_fuzz(void)
{
    u8 t[FB]; struct ax_fadt_info i; u8 a, b;
    for (int it = 0; it < 200000; it++) {
        u32 len = 116 + rnd() % 140;
        mk_fadt(t, len, 5);
        int flips = 1 + (int)(rnd() % 4);
        for (int k = 0; k < flips; k++) t[rnd() % len] = (u8)rnd();
        if (rnd() & 1) { w32(t + 4, len); fix_sum(t, len); }          /* mostly keep it checksum-valid */
        u32 n = (rnd() % 8 == 0) ? rnd() % len : len;
        int r = parse_copy(t, n, &i);
        if (r == 0) {
            CHECK(i.pm1a_cnt_blk <= 0xFFFF && i.pm1b_cnt_blk <= 0xFFFF && i.pm1a_evt_blk <= 0xFFFF && i.smi_cmd <= 0xFFFF);
            CHECK(i.length <= n);
        } else CHECK(i.pm1a_cnt_blk == 0 && i.length == 0);
    }
    u8 aml[64], d[128];
    for (int it = 0; it < 200000; it++) {
        u32 n = 4 + rnd() % 40;
        for (u32 k = 0; k < n; k++) aml[k] = (u8)rnd();
        if (rnd() & 1) { memcpy(aml, "\x08_S5_\x12", 6); }
        if (n > 6 && (rnd() & 1)) { aml[6] = (u8)(rnd() % 12); }
        u32 dl = mk_dsdt(d, aml, n);
        a = 0x77; b = 0x66;
        int r = s5_copy(d, dl, &a, &b);
        if (r == 0) CHECK(a <= 7 && b <= 7); else CHECK(a == 0x77 && b == 0x66);
    }
}

int main(void)
{
    test_fadt(); test_aml(); test_load(); test_fuzz();
    printf("MOCK acpi_fadt: checks=%d fail=%d\n", checks, fails);
    return fails != 0;
}
