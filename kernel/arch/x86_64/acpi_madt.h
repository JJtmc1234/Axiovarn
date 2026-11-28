/* SPDX-License-Identifier: GPL-3.0-only */
/* ACPI RSDP/RSDT/XSDT/MADT parser. Pure: no globals, no libc, no kernel deps.
 * Physical memory is reached only through the caller's map callback, so the
 * same code runs in the kernel (HHDM) and in host unit tests (fixtures).
 * Owner: L04-W06. */
#ifndef AX_ARCH_X86_64_ACPI_MADT_H
#define AX_ARCH_X86_64_ACPI_MADT_H

#include <stddef.h>
#include <stdint.h>

#define ACPI_MAX_CPUS      256
#define ACPI_MAX_IOAPICS   16
#define ACPI_MAX_OVERRIDES 32
#define ACPI_MAX_NMIS      32

/* Return codes (0 = ok). */
#define ACPI_OK            0
#define ACPI_E_INVAL      (-1)  /* null/zero argument */
#define ACPI_E_BADSIG     (-2)
#define ACPI_E_BADSUM     (-3)
#define ACPI_E_TRUNC      (-4)  /* table or entry runs past its length */
#define ACPI_E_NOTFOUND   (-5)  /* no MADT in the root table */
#define ACPI_E_MAP        (-6)  /* map callback failed */

/* Maps `len` bytes at physical `phys` and returns a readable pointer, or NULL. */
typedef const void *(*acpi_map_fn)(uint64_t phys, size_t len, void *ctx);

/* MADT LAPIC / x2APIC flags */
#define ACPI_CPU_ENABLED         (1u << 0)
#define ACPI_CPU_ONLINE_CAPABLE  (1u << 1)

/* MPS INTI flags (ISO and NMI entries): polarity bits 0-1, trigger bits 2-3 */
#define ACPI_INTI_POL_MASK   0x3u   /* 0 bus default, 1 active high, 3 active low */
#define ACPI_INTI_TRIG_MASK  0xCu   /* 0 bus default, 4 edge, 12 level */

struct acpi_cpu {
	uint32_t apic_id;      /* 8-bit xAPIC id or 32-bit x2APIC id */
	uint32_t acpi_uid;
	uint32_t flags;        /* ACPI_CPU_* */
	uint8_t  is_x2apic;
};

struct acpi_ioapic {
	uint8_t  id;
	uint32_t addr;         /* physical MMIO base */
	uint32_t gsi_base;
};

struct acpi_iso {          /* interrupt source override */
	uint8_t  bus;          /* 0 = ISA */
	uint8_t  source;       /* ISA IRQ */
	uint32_t gsi;
	uint16_t flags;        /* MPS INTI flags */
};

struct acpi_nmi {          /* LAPIC or x2APIC NMI */
	uint32_t acpi_uid;     /* 0xFFFFFFFF = all processors */
	uint16_t flags;
	uint8_t  lint;         /* 0 or 1 */
};

struct acpi_madt_info {
	uint64_t lapic_base;   /* physical; honours the type 5 address override */
	uint32_t madt_flags;   /* bit 0: dual 8259 present */
	uint32_t ncpus;
	uint32_t nioapics;
	uint32_t noverrides;
	uint32_t nnmis;
	uint8_t  truncated;    /* a fixed array overflowed; counts stop at capacity */
	struct acpi_cpu    cpus[ACPI_MAX_CPUS];
	struct acpi_ioapic ioapics[ACPI_MAX_IOAPICS];
	struct acpi_iso    overrides[ACPI_MAX_OVERRIDES];
	struct acpi_nmi    nmis[ACPI_MAX_NMIS];
};

/* Parse a MADT already mapped at `madt` (`avail` readable bytes). Validates the
 * signature, length and checksum. `out` is zeroed first. */
int acpi_madt_parse(const void *madt, size_t avail, struct acpi_madt_info *out);

/* Validate the RSDP at `rsdp` (v1: 20 bytes, v2+: `length` bytes), walk the
 * XSDT (RSDT if revision < 2 or no XSDT) and return the MADT's physical
 * address in *madt_phys. */
int acpi_find_madt(const void *rsdp, acpi_map_fn map, void *ctx, uint64_t *madt_phys);

/* Convenience: find, map and parse in one call. */
int acpi_madt_load(const void *rsdp, acpi_map_fn map, void *ctx, struct acpi_madt_info *out);

/* Resolve an ISA IRQ to its GSI and flags using the override table.
 * No override: gsi = irq, flags = 0 (bus default). */
void acpi_isa_irq_to_gsi(const struct acpi_madt_info *info, uint8_t irq,
			 uint32_t *gsi, uint16_t *flags);

#endif
