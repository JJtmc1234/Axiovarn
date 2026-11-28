/* SPDX-License-Identifier: GPL-3.0-only */
/* acpi_tables.h - the one ACPI table finder (proposal agents/L01-W03/ACPI-FINDER.md, approved by L04).
 * Owner: L04 (L04-W14 reviews). Written by L01-W03.
 *
 *   const void *t = ax_acpi_find_table("MCFG", 0);    // idx-th valid table, whole table mapped read-only
 *   u32 len = ax_acpi_table_len(t);
 *   ...
 *   ax_acpi_put_table(t);                              // exactly once per successful find
 *
 * Memory access is injected into the core (ax_acpi_find_table_in) so host tests can drive it with
 * hand-built tables; the kernel wrapper binds ax_phys_map_ro / ax_phys_unmap_ro and uses
 * ax_boot_info()->rsdp_phys. Nothing the firmware says is trusted: every length is range checked
 * before the memory is read, every table is checksummed, and all multi-byte reads are bytewise. */
#ifndef AX_ACPI_TABLES_H
#define AX_ACPI_TABLES_H

#include <stddef.h>
#include <stdint.h>
#include <ax/types.h>

/* ax/mmio.h (T005, branch agent/L04-W06-mm) may not be on main yet. Use it when present, else
 * declare the same signatures. TEMPORARY: delete the #else branch once ax/mmio.h is on main. */
#if __has_include(<ax/mmio.h>)
#include <ax/mmio.h>
#else
void *ax_mmio_map(uint64_t phys, size_t len);
void ax_mmio_unmap(void *virt, size_t len);
const void *ax_phys_map_ro(uint64_t phys, size_t len);
void ax_phys_unmap_ro(const void *virt, size_t len);
#endif

#define ACPI_SDT_HDR_LEN        36u
#define ACPI_MAX_TABLE_LEN      (16u * 1024u * 1024u)
#define ACPI_MAX_ROOT_ENTRIES   64u      /* tables listed after the 64th root entry are invisible (logged) */
#define ACPI_RSDP_V1_LEN        20u
#define ACPI_RSDP_V2_MAX_LEN    4096u
#define ACPI_PHYS_LIMIT         (1ull << 52)
#define ACPI_KERNEL_MAX_TABLE_LEN (1u * 1024u * 1024u)   /* kernel wrapper: early page-table pool is small, MADT is KiB */

/* Failure reasons (int *err out-parameter, 0 = success). */
#define AX_ACPI_OK          0
#define AX_ACPI_E_NORSDP  (-1)  /* no RSDP address from the bootloader */
#define AX_ACPI_E_MAP     (-2)  /* the RSDP or a root table could not be mapped (HHDM does not cover it, mapper failed) */
#define AX_ACPI_E_RSDP    (-3)  /* RSDP signature, checksum or length bad */
#define AX_ACPI_E_NOROOT  (-4)  /* neither XSDT nor RSDT is valid */
#define AX_ACPI_E_NOTFOUND (-5) /* root table fine, no (more) table with that signature: normal end of an idx loop */
#define AX_ACPI_E_INVALID (-6)  /* tables with that signature exist but all are invalid or unmappable */
#define AX_ACPI_E_ARGS    (-7)  /* NULL/zero argument */

/* Little-endian u32 at offset 4 of a table returned by the finder (already validated). */
static inline u32 ax_acpi_table_len(const void *table)
{
    const u8 *p = table;
    return (u32)p[4] | ((u32)p[5] << 8) | ((u32)p[6] << 16) | ((u32)p[7] << 24);
}

/* ---- what callers use ----------------------------------------------------------------------
 * Find the idx-th (0-based) valid table with signature `sig` (4 characters, need not be NUL
 * terminated) listed in the XSDT (RSDP revision >= 2) or RSDT, from ax_boot_info()->rsdp_phys.
 * Returns a read-only mapping of the WHOLE table (header at offset 0) or NULL.
 * Valid = header length 36..ACPI_MAX_TABLE_LEN, no physical wrap or address >= 2^52, bytes sum to 0.
 * Invalid or unmappable entries are skipped, so idx counts valid matches only. NULL also means: idx past
 * the last match, no or bad RSDP, no usable root table. At most ACPI_MAX_ROOT_ENTRIES root entries are
 * examined (one printk if the root table is longer). Stateless: every call walks from the RSDP.
 * Unmap rule: the finder unmaps everything it mapped except the returned table. The caller releases
 * that one with ax_acpi_put_table, exactly once.
 * Memory access is chosen at run time: ax_phys_map_ro if T005 is linked (weak reference), else the HHDM
 * (virt = hhdm_offset + phys) but only for ranges the boot memory map says the HHDM covers.
 * Tables are capped at ACPI_KERNEL_MAX_TABLE_LEN (1 MiB) here.
 * Cost and limits (review by L04-W14): every root entry's 36 byte header is mapped (one at a time) to read its
 * signature, and ax_mmio_unmap keeps page-table pages, so each distinct 2 MiB region the tables touch costs one
 * page-table page from the early pool. Fine where tables cluster and free when the HHDM covers them (base rev 4),
 * but do not raise ACPI_MAX_ROOT_ENTRIES blindly.
 * Call order: run it AFTER T005 memory init (ax_mm_early_init), because with the mapper linked it calls
 * ax_phys_map_ro, and printk (used for failure lines) only works after L06's console init.
 * Failure reasons: the simple form logs one printk line per failure class (but stays quiet for
 * AX_ACPI_E_NOTFOUND, the normal end of an idx loop); the _err form also returns the reason. */
const void *ax_acpi_find_table(const char sig[4], unsigned idx);
const void *ax_acpi_find_table_err(const char sig[4], unsigned idx, int *err);   /* err may be NULL; no logging */
void ax_acpi_put_table(const void *table);   /* unmaps ax_acpi_table_len(table) bytes; NULL is a no-op */

/* ---- injectable core (host tests, early users with their own mapper) ---- */
struct ax_acpi_mem {
    const void *(*map)(u64 phys, size_t len, void *ctx);      /* readable, exactly len bytes, or NULL */
    void (*unmap)(const void *virt, size_t len, void *ctx);   /* may be NULL when map needs no release */
    void *ctx;
    u32 max_table_len;     /* 0 = ACPI_MAX_TABLE_LEN (16 MiB) */
};
/* err may be NULL. */
const void *ax_acpi_find_table_in(const struct ax_acpi_mem *m, u64 rsdp_phys, const char sig[4], unsigned idx,
                                  int *err);
/* The two kernel bindings, public so early code and tests can pick one explicitly. */
const struct ax_acpi_mem *ax_acpi_mmio_mem(void);   /* ax_phys_map_ro / ax_phys_unmap_ro, 1 MiB cap */
const struct ax_acpi_mem *ax_acpi_hhdm_mem(void);   /* HHDM, only where the boot memmap says it is mapped, 1 MiB cap */
void ax_acpi_put_table_in(const struct ax_acpi_mem *m, const void *table);

#endif
