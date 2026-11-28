/* SPDX-License-Identifier: MIT */
#include "axtest.h"
#ifndef HAVE_MADT
int run_madt(void) { AXT_BEGIN("host_madt"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <string.h>
#include <stdlib.h>
#include "acpi_madt.h"

/* ---- fixture builder (independent of the parser) ---- */
struct fx { uint8_t b[8192]; size_t n; };
static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, v >> 32); }
static void fix_sum(uint8_t *t, size_t len, size_t at)
{ uint8_t s = 0; t[at] = 0; for (size_t i = 0; i < len; i++) s += t[i]; t[at] = (uint8_t)-s; }

static void sdt_hdr(struct fx *f, const char *sig, uint32_t lapic, uint32_t flags)
{
    memset(f, 0, sizeof *f);
    memcpy(f->b, sig, 4); f->b[8] = 3;
    put32(f->b + 36, lapic); put32(f->b + 40, flags);
    f->n = 44;
}
static void fin(struct fx *f) { put32(f->b + 4, (uint32_t)f->n); fix_sum(f->b, f->n, 9); }
static uint8_t *ent(struct fx *f, uint8_t type, uint8_t len)
{ uint8_t *e = f->b + f->n; e[0] = type; e[1] = len; f->n += len; return e; }
static void lapic(struct fx *f, uint8_t uid, uint8_t id, uint32_t fl)
{ uint8_t *e = ent(f, 0, 8); e[2] = uid; e[3] = id; put32(e + 4, fl); }
static void x2apic(struct fx *f, uint32_t id, uint32_t fl, uint32_t uid)
{ uint8_t *e = ent(f, 9, 16); put32(e + 4, id); put32(e + 8, fl); put32(e + 12, uid); }
static void ioapic(struct fx *f, uint8_t id, uint32_t addr, uint32_t gsi)
{ uint8_t *e = ent(f, 1, 12); e[2] = id; put32(e + 4, addr); put32(e + 8, gsi); }
static void iso(struct fx *f, uint8_t bus, uint8_t src, uint32_t gsi, uint16_t fl)
{ uint8_t *e = ent(f, 2, 10); e[2] = bus; e[3] = src; put32(e + 4, gsi); put16(e + 8, fl); }
static void nmi(struct fx *f, uint8_t uid, uint16_t fl, uint8_t lint)
{ uint8_t *e = ent(f, 4, 6); e[2] = uid; put16(e + 3, fl); e[5] = lint; }

static struct acpi_madt_info info;

/* ---- RSDP/XSDT fixture served through map_fn: phys == offset into one arena ---- */
static uint8_t arena[65536];
static const void *map_arena(uint64_t phys, size_t len, void *ctx)
{ (void)ctx; return phys + len <= sizeof arena ? arena + phys : NULL; }

int run_madt(void)
{
    struct fx f;
    AXT_BEGIN("host_madt");

    /* valid table with every entry kind */
    sdt_hdr(&f, "APIC", 0xFEE00000, 1);
    lapic(&f, 0, 0, 1); lapic(&f, 1, 2, 1); lapic(&f, 2, 4, 2);
    x2apic(&f, 0x100, 1, 9);
    ioapic(&f, 1, 0xFEC00000, 0);
    iso(&f, 0, 0, 2, 0); iso(&f, 0, 9, 9, 0xF);
    nmi(&f, 0xFF, 5, 1);
    fin(&f);
    AXT_EQ("valid_returns_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_EQ("valid_lapic_base", info.lapic_base, 0xFEE00000);
    AXT_EQ("valid_flags", info.madt_flags, 1);
    AXT_EQ("valid_ncpus", info.ncpus, 4);
    AXT_CHECK("cpu0_fields", info.cpus[0].apic_id == 0 && info.cpus[0].acpi_uid == 0 && info.cpus[0].flags == 1 && !info.cpus[0].is_x2apic);
    AXT_CHECK("cpu1_apic_id_not_uid", info.cpus[1].apic_id == 2 && info.cpus[1].acpi_uid == 1);
    AXT_EQ("cpu2_online_capable_flag", info.cpus[2].flags & ACPI_CPU_ONLINE_CAPABLE, ACPI_CPU_ONLINE_CAPABLE);
    AXT_CHECK("x2apic_cpu", info.cpus[3].is_x2apic && info.cpus[3].apic_id == 0x100 && info.cpus[3].acpi_uid == 9);
    AXT_EQ("ioapic_count", info.nioapics, 1);
    AXT_CHECK("ioapic_fields", info.ioapics[0].id == 1 && info.ioapics[0].addr == 0xFEC00000 && info.ioapics[0].gsi_base == 0);
    AXT_EQ("iso_count", info.noverrides, 2);
    AXT_CHECK("iso0_irq0_to_gsi2", info.overrides[0].source == 0 && info.overrides[0].gsi == 2);
    AXT_CHECK("iso1_fields", info.overrides[1].source == 9 && info.overrides[1].gsi == 9 && info.overrides[1].flags == 0xF);
    AXT_EQ("nmi_count", info.nnmis, 1);
    AXT_CHECK("nmi_all_cpus", info.nmis[0].acpi_uid == 0xFFFFFFFFu && info.nmis[0].flags == 5 && info.nmis[0].lint == 1);
    AXT_EQ("not_truncated", info.truncated, 0);

    /* ISA IRQ -> GSI helper */
    {
        uint32_t g; uint16_t fl;
        acpi_isa_irq_to_gsi(&info, 0, &g, &fl);  AXT_CHECK("isa0_overridden_to_gsi2", g == 2 && fl == 0);
        acpi_isa_irq_to_gsi(&info, 9, &g, &fl);  AXT_CHECK("isa9_override_flags", g == 9 && fl == 0xF);
        acpi_isa_irq_to_gsi(&info, 4, &g, &fl);  AXT_CHECK("isa4_identity_default", g == 4 && fl == 0);
    }

    /* LAPIC address override (type 5) */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0);
    { uint8_t *e = ent(&f, 5, 12); put64(e + 4, 0xFFFFF000FEE00000ull); }
    fin(&f);
    AXT_EQ("override_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_EQ("lapic_override_64bit", info.lapic_base, 0xFFFFF000FEE00000ull);

    /* x2APIC NMI (type 10) */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0);
    { uint8_t *e = ent(&f, 10, 12); put16(e + 2, 0xA); put32(e + 4, 7); e[8] = 1; }
    fin(&f);
    AXT_EQ("x2nmi_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_CHECK("x2nmi_fields", info.nnmis == 1 && info.nmis[0].acpi_uid == 7 && info.nmis[0].flags == 0xA && info.nmis[0].lint == 1);

    /* unknown entry type is skipped, later entries still parsed */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0);
    ent(&f, 0x7F, 6); lapic(&f, 0, 0, 1); fin(&f);
    AXT_EQ("unknown_type_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_EQ("unknown_type_skipped_then_cpu", info.ncpus, 1);

    /* empty table (no entries) */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); fin(&f);
    AXT_EQ("no_entries_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_EQ("no_entries_zero_cpus", info.ncpus, 0);

    /* error paths */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); lapic(&f, 0, 0, 1); fin(&f);
    {
        struct fx g;
        g = f; g.b[9] ^= 0x5A;
        AXT_EQ("bad_checksum", acpi_madt_parse(g.b, g.n, &info), ACPI_E_BADSUM);
        g = f; memcpy(g.b, "XSDT", 4); fix_sum(g.b, g.n, 9);
        AXT_EQ("bad_signature", acpi_madt_parse(g.b, g.n, &info), ACPI_E_BADSIG);
        AXT_EQ("avail_less_than_len_truncated", acpi_madt_parse(f.b, f.n - 1, &info), ACPI_E_TRUNC);
        AXT_EQ("avail_below_header_truncated", acpi_madt_parse(f.b, 43, &info), ACPI_E_TRUNC);
        AXT_EQ("null_table_inval", acpi_madt_parse(NULL, 100, &info), ACPI_E_INVAL);
        AXT_EQ("null_out_inval", acpi_madt_parse(f.b, f.n, NULL), ACPI_E_INVAL);
        g = f; put32(g.b + 4, 40); fix_sum(g.b, 40, 9);
        AXT_EQ("length_below_header_truncated", acpi_madt_parse(g.b, g.n, &info), ACPI_E_TRUNC);
        g = f; put32(g.b + 4, 0xFFFFFFFFu);
        AXT_EQ("huge_length_truncated", acpi_madt_parse(g.b, g.n, &info), ACPI_E_TRUNC);
    }
    /* output is zeroed even on failure */
    memset(&info, 0xEE, sizeof info);
    (void)acpi_madt_parse(f.b, 43, &info);
    AXT_CHECK("out_zeroed_on_error", info.ncpus == 0 && info.lapic_base == 0 && info.truncated == 0);

    /* entry-level corruption (checksums fixed up so only the entry is bad) */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 0, 2); e[1] = 0; } fin(&f);   /* zero length: must not loop forever */
    AXT_EQ("zero_len_entry_rejected", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 0, 2); e[1] = 1; } fin(&f);
    AXT_EQ("len1_entry_rejected", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); lapic(&f, 0, 0, 1); f.b[44 + 1] = 200; fin(&f);
    AXT_EQ("entry_past_end_rejected", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 0, 4); (void)e; } fin(&f);
    AXT_EQ("lapic_entry_too_short", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 1, 6); (void)e; } fin(&f);
    AXT_EQ("ioapic_entry_too_short", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 2, 6); (void)e; } fin(&f);
    AXT_EQ("iso_entry_too_short", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); { uint8_t *e = ent(&f, 9, 8); (void)e; } fin(&f);
    AXT_EQ("x2apic_entry_too_short", acpi_madt_parse(f.b, f.n, &info), ACPI_E_TRUNC);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0); lapic(&f, 0, 0, 1); f.b[f.n++] = 0; fin(&f);
    AXT_EQ("one_trailing_byte_ignored", acpi_madt_parse(f.b, f.n, &info), 0);

    /* capacity overflow sets truncated and never writes past the arrays (ASan checks) */
    sdt_hdr(&f, "APIC", 0xFEE00000, 0);
    for (int i = 0; i < 300; i++) { if (f.n + 8 > sizeof f.b) break; lapic(&f, i & 0xFF, i & 0xFF, 1); }
    fin(&f);
    AXT_EQ("overflow_cpus_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_EQ("overflow_cpus_clamped", info.ncpus, ACPI_MAX_CPUS);
    AXT_EQ("overflow_sets_truncated", info.truncated, 1);
    sdt_hdr(&f, "APIC", 0xFEE00000, 0);
    for (int i = 0; i < ACPI_MAX_IOAPICS + 3; i++) ioapic(&f, i, 0xFEC00000 + i * 0x1000, i * 24);
    for (int i = 0; i < ACPI_MAX_OVERRIDES + 3; i++) iso(&f, 0, i, i, 0);
    for (int i = 0; i < ACPI_MAX_NMIS + 3; i++) nmi(&f, i, 0, 0);
    fin(&f);
    AXT_EQ("overflow_misc_ok", acpi_madt_parse(f.b, f.n, &info), 0);
    AXT_CHECK("overflow_misc_clamped", info.nioapics == ACPI_MAX_IOAPICS && info.noverrides == ACPI_MAX_OVERRIDES && info.nnmis == ACPI_MAX_NMIS);

    /* RSDP -> XSDT/RSDT -> MADT through map_fn */
    {
        struct fx m, x; uint8_t rsdp[36]; uint64_t phys = 0; size_t madt_at = 0x1000, root_at = 0x2000;
        sdt_hdr(&m, "APIC", 0xFEE00000, 1); lapic(&m, 0, 0, 1); ioapic(&m, 1, 0xFEC00000, 0); fin(&m);

        memset(arena, 0, sizeof arena); memcpy(arena + madt_at, m.b, m.n);
        memset(&x, 0, sizeof x); memcpy(x.b, "XSDT", 4); x.n = 36 + 8 * 2;
        put64(x.b + 36, 0x3000);                 /* a non-MADT table first */
        memcpy(arena + 0x3000, "FACP", 4); put32(arena + 0x3000 + 4, 36);
        put64(x.b + 44, madt_at);
        put32(x.b + 4, (uint32_t)x.n); fix_sum(x.b, x.n, 9);
        memcpy(arena + root_at, x.b, x.n);

        memset(rsdp, 0, sizeof rsdp); memcpy(rsdp, "RSD PTR ", 8); rsdp[15] = 2;
        put32(rsdp + 20, 36); put64(rsdp + 24, root_at);
        fix_sum(rsdp, 20, 8);                    /* v1 checksum at byte 8 */
        { uint8_t s = 0; rsdp[32] = 0; for (int i = 0; i < 36; i++) s += rsdp[i]; rsdp[32] = (uint8_t)-s; }
        AXT_EQ("rsdp_v2_find_ok", acpi_find_madt(rsdp, map_arena, NULL, &phys), 0);
        AXT_EQ("rsdp_v2_madt_phys", phys, madt_at);
        AXT_EQ("rsdp_v2_load_ok", acpi_madt_load(rsdp, map_arena, NULL, &info), 0);
        AXT_CHECK("rsdp_v2_load_contents", info.ncpus == 1 && info.nioapics == 1 && info.lapic_base == 0xFEE00000);

        { uint8_t r2[36]; memcpy(r2, rsdp, 36); r2[0] = 'X';
          AXT_EQ("rsdp_bad_signature", acpi_find_madt(r2, map_arena, NULL, &phys), ACPI_E_BADSIG); }
        { uint8_t r2[36]; memcpy(r2, rsdp, 36); r2[9] ^= 1;
          AXT_EQ("rsdp_bad_v1_checksum", acpi_find_madt(r2, map_arena, NULL, &phys), ACPI_E_BADSUM); }
        { uint8_t r2[36]; memcpy(r2, rsdp, 36); r2[33] ^= 1;
          AXT_EQ("rsdp_bad_extended_checksum", acpi_find_madt(r2, map_arena, NULL, &phys), ACPI_E_BADSUM); }
        AXT_EQ("rsdp_null_inval", acpi_find_madt(NULL, map_arena, NULL, &phys), ACPI_E_INVAL);
        AXT_EQ("rsdp_null_map_inval", acpi_find_madt(rsdp, NULL, NULL, &phys), ACPI_E_INVAL);

        arena[root_at + 9] ^= 0x33;              /* corrupt XSDT checksum */
        AXT_EQ("xsdt_bad_checksum", acpi_find_madt(rsdp, map_arena, NULL, &phys), ACPI_E_BADSUM);
        arena[root_at + 9] ^= 0x33;
        put64(arena + root_at + 44, 0x3000);      /* only non-MADT tables */
        fix_sum(arena + root_at, x.n, 9);
        AXT_EQ("no_madt_notfound", acpi_find_madt(rsdp, map_arena, NULL, &phys), ACPI_E_NOTFOUND);
        put64(arena + root_at + 44, 0x7FFFFFFF0000ull); /* unmappable pointer */
        fix_sum(arena + root_at, x.n, 9);
        AXT_EQ("unmappable_entry_map_error", acpi_find_madt(rsdp, map_arena, NULL, &phys), ACPI_E_MAP);

        /* v1 RSDP with RSDT (32-bit pointers) */
        { uint8_t r1[20]; struct fx rs;
          memset(&rs, 0, sizeof rs); memcpy(rs.b, "RSDT", 4); rs.n = 36 + 4;
          put32(rs.b + 36, madt_at); put32(rs.b + 4, (uint32_t)rs.n); fix_sum(rs.b, rs.n, 9);
          memcpy(arena + 0x4000, rs.b, rs.n);
          memset(r1, 0, 20); memcpy(r1, "RSD PTR ", 8); r1[15] = 0; put32(r1 + 16, 0x4000); fix_sum(r1, 20, 8);
          AXT_EQ("rsdp_v1_rsdt_ok", acpi_find_madt(r1, map_arena, NULL, &phys), 0);
          AXT_EQ("rsdp_v1_madt_phys", phys, madt_at);
          r1[15] = 0; memcpy(arena + 0x4000, "XSDT", 4); fix_sum(arena + 0x4000, rs.n, 9);
          AXT_EQ("rsdt_wrong_signature", acpi_find_madt(r1, map_arena, NULL, &phys), ACPI_E_BADSIG); }
    }
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
