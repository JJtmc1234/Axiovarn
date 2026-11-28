/* SPDX-License-Identifier: GPL-3.0-only */
/* acpi_fadt.h - FADT parser and `_S5_` finder (T031 slice A). No interpreter, no unbounded loops.
 *
 * Two pure parsers that read ONLY from the buffer they are given (no mapper calls, no printk):
 *   ax_fadt_parse(buf, len, &info)   FADT ("FACP") bytes -> ports, flags, reset register, DSDT address
 *   ax_aml_find_s5(buf, len, &a, &b) DSDT bytes (whole table incl. header) -> SLP_TYPa / SLP_TYPb
 * and one loader that wires them to the table finder (injectable memory like ax_acpi_find_table_in):
 *   ax_fadt_load_in(mem, rsdp_phys, &info)   kernel wrapper: ax_fadt_load(&info)
 *
 * Spec reading (ACPI 6.x, FADT offsets): SCI_INT 46 (u16), SMI_CMD 48, ACPI_ENABLE 52, ACPI_DISABLE 53,
 * PM1a_EVT 56, PM1b_EVT 60, PM1a_CNT 64, PM1b_CNT 68, PM1_EVT_LEN 88, PM1_CNT_LEN 89, FLAGS 112,
 * RESET_REG 116 (12 byte GAS), RESET_VALUE 128, X_DSDT 140, X_PM1a_EVT 148, X_PM1b_EVT 160,
 * X_PM1a_CNT 172, X_PM1b_CNT 184. Fields beyond the table's length field are absent (read as 0).
 * X_ (GAS) fields win over the 32-bit fields only when they are I/O space (space id 1), nonzero and
 * <= 0xFFFF; a GAS in another space is ignored and the 32-bit field is used. Ports are I/O ports. */
#ifndef AX_ACPI_FADT_H
#define AX_ACPI_FADT_H

#include <ax/types.h>
#include "acpi_tables.h"

/* ax_fadt_parse / ax_fadt_load_in return 0 or one of these. */
#define AX_FADT_OK        0
#define AX_FADT_E_ARGS   (-1)   /* NULL pointer */
#define AX_FADT_E_SHORT  (-2)   /* buffer or length field < 116 (a FADT up to FLAGS) or < 36 */
#define AX_FADT_E_SIG    (-3)   /* signature is not "FACP" */
#define AX_FADT_E_LEN    (-4)   /* length field > buffer length, or > ACPI_MAX_TABLE_LEN */
#define AX_FADT_E_SUM    (-5)   /* the table's bytes (length field) do not sum to 0 */
#define AX_FADT_E_FIELD  (-6)   /* port above 0xFFFF, or PM1 block length too small for its port. Policy (L01): a
                                   PM1_EVT_LEN < 4 with an event port set fails the WHOLE parse, even if PM1a_CNT is fine */
#define AX_FADT_E_NOFADT (-7)   /* ax_fadt_load_in: finder has no valid "FACP" */

/* ax_aml_find_s5 / info.s5_status */
#define AX_AML_OK          0
#define AX_AML_E_ARGS     (-1)
#define AX_AML_E_NOTFOUND (-2)  /* no NameOp `_S5_` in the table (or no DSDT address at all) */
#define AX_AML_E_MALFORMED (-3) /* `_S5_` found but the package is truncated, has < 2 elements, a non
                                   integer element, a value above 7, or does not fit the table */
#define AX_AML_E_DSDT     (-4)  /* load only: DSDT unmappable, bad signature/length/checksum */

struct ax_fadt_gas {
    u8 space_id;       /* 0 system memory, 1 system I/O, 2 PCI config, ... */
    u8 bit_width, bit_offset, access_size;
    u64 address;
};

#define AX_FADT_FLAG_RESET_REG_SUP (1u << 10)   /* FLAGS bit 10: RESET_REG_SUP */
#define AX_FADT_FLAG_HW_REDUCED    (1u << 20)   /* FLAGS bit 20: HW_REDUCED_ACPI */

struct ax_fadt_info {
    u8  revision;              /* header revision byte */
    u32 length;                /* header length field */
    u16 sci_int;
    u32 smi_cmd;               /* I/O port, 0 = none (ACPI mode already on, or hw-reduced) */
    u8  acpi_enable, acpi_disable;
    u32 pm1a_evt_blk, pm1b_evt_blk;   /* I/O ports, 0 = absent */
    u32 pm1a_cnt_blk, pm1b_cnt_blk;   /* I/O ports, 0 = absent */
    u8  pm1_evt_len, pm1_cnt_len;
    u32 flags;
    bool hw_reduced;           /* flags bit 20 */
    struct ax_fadt_gas reset_reg;
    u8  reset_value;
    bool reset_supported;      /* RESET_REG_SUP set AND the GAS is memory/IO/PCI space, 8 (or 0) bits, address != 0 */
    u64 dsdt_phys;             /* X_DSDT if nonzero, else DSDT; 0 = none */
    /* `_S5_`, filled by ax_fadt_load_in only. */
    int s5_status;             /* AX_AML_*; the caller must use the documented fallback when != AX_AML_OK */
    u8  slp_typa, slp_typb;    /* valid only when s5_status == AX_AML_OK; 0..7 */
};

/* buf = whole FADT, len = bytes available. Zeroes *out first. */
int ax_fadt_parse(const u8 *buf, u32 len, struct ax_fadt_info *out);

/* buf = whole DSDT (36 byte header + AML), len = bytes available. The header is checked (signature
 * "DSDT", length field <= len, checksum). Finds the first well-formed NameOp(`_S5_`) PackageOp whose first
 * two elements are integers (ZeroOp, OneOp, BytePrefix, WordPrefix, DWordPrefix) 0..7. *a and *b are
 * untouched on failure. Reads each byte at most a few times: bounded by len.
 * KNOWN LIMIT (W12 F1): this is a byte scan, not an AML walk. A Buffer/String whose data contains a complete
 * `08 _S5_ 12 ..` pattern before the real object would be taken for it. Not seen in firmware, accepted for v1;
 * the DSDT checksum is required (policy, L01): a bad one gives AX_AML_E_MALFORMED, so the load reports
 * s5_status != AX_AML_OK and the caller uses its documented fallback SLP_TYP. */
int ax_aml_find_s5(const u8 *buf, u32 len, u8 *a, u8 *b);

/* Finder + FADT + DSDT. 0 = FADT ok (s5_status says how `_S5_` went); negative AX_FADT_E_*. */
int ax_fadt_load_in(const struct ax_acpi_mem *m, u64 rsdp_phys, struct ax_fadt_info *out);
int ax_fadt_load(struct ax_fadt_info *out);   /* kernel: ax_acpi_find_table / ax_acpi_mmio_mem binding */

#endif
