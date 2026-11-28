// SPDX-License-Identifier: MIT
/* Synthetic FADT and DSDT builders for the ACPI power slice (T031-A). Owner: L01-W04.
 * MOCK: these are hand-built tables, NOT dumps of real firmware. Field offsets follow the ACPI spec FADT
 * layout. apm_fadt_q35_observed()/apm_fadt_pc_observed() reproduce field values OBSERVED on QEMU 11.1.2
 * (L01-W09's real serial logs); apm_fadt_default() is the q35 one.
 *
 * All builders write into a caller buffer, return the table length in bytes (the length actually emitted),
 * and return 0 on bad arguments or when the buffer is too small (they never write past cap).
 * Pass the result to the code under test through apm_exact_copy() (apm_test.h) so ASan sees overreads.
 *
 * FADT: apm_build_fadt(). Fault knobs: len (short / oversized), bad_checksum, bad signature, with_x.
 * DSDT: apm_build_dsdt() with a valid or faulty `_S5_` object, plus apm_expect telling the test what a
 * correct parser must answer. Policy for the "either" cases is in the comment at enum apm_found. */
#ifndef APM_TABLES_H
#define APM_TABLES_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define APM_SDT_HDR_LEN   36
#define APM_CSUM_OFF       9
#define APM_FADT_MAX_LEN 276   /* ACPI 6.x FADT; the builder composes this much and cuts to cfg.len */

/* FADT field offsets (ACPI spec, table "FADT format") */
#define APM_FADT_DSDT          40
#define APM_FADT_SCI_INT       46
#define APM_FADT_SMI_CMD       48
#define APM_FADT_ACPI_ENABLE   52
#define APM_FADT_ACPI_DISABLE  53
#define APM_FADT_PM1A_EVT      56
#define APM_FADT_PM1B_EVT      60
#define APM_FADT_PM1A_CNT      64
#define APM_FADT_PM1B_CNT      68
#define APM_FADT_PM1_EVT_LEN   88
#define APM_FADT_PM1_CNT_LEN   89
#define APM_FADT_FLAGS        112
#define APM_FADT_RESET_REG    116   /* 12-byte generic address structure */
#define APM_FADT_RESET_VALUE  128
#define APM_FADT_X_DSDT       140
#define APM_FADT_X_PM1A_EVT   148   /* GAS, 12 bytes each */
#define APM_FADT_X_PM1B_EVT   160
#define APM_FADT_X_PM1A_CNT   172
#define APM_FADT_X_PM1B_CNT   184

/* FADT flags */
#define APM_FADT_F_RESET_REG_SUP (1u << 10)
#define APM_FADT_F_HW_REDUCED    (1u << 20)

/* GAS address space ids */
#define APM_GAS_MEM 0
#define APM_GAS_IO  1

static inline void apm_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void apm_put32(uint8_t *p, uint32_t v) { apm_put16(p, (uint16_t)v); apm_put16(p + 2, (uint16_t)(v >> 16)); }
static inline void apm_put64(uint8_t *p, uint64_t v) { apm_put32(p, (uint32_t)v); apm_put32(p + 4, (uint32_t)(v >> 32)); }

/* Standard table header: signature, length, revision, OEM strings. Checksum left 0 until apm_fix_checksum. */
static inline void apm_sdt_init(uint8_t *t, const char sig[4], uint32_t len, uint8_t rev)
{
	memset(t, 0, APM_SDT_HDR_LEN);
	memcpy(t, sig, 4);
	apm_put32(t + 4, len);
	t[8] = rev;
	memcpy(t + 10, "AXVTST", 6);
	memcpy(t + 16, "APMMOCK ", 8);
	apm_put32(t + 24, 1);
	memcpy(t + 28, "AXVT", 4);
	apm_put32(t + 32, 1);
}

/* Make the first len bytes sum to 0 by setting the checksum byte at offset 9. */
static inline void apm_fix_checksum(uint8_t *t, size_t len)
{
	uint8_t s = 0;
	size_t i;

	t[APM_CSUM_OFF] = 0;
	for (i = 0; i < len; i++)
		s = (uint8_t)(s + t[i]);
	t[APM_CSUM_OFF] = (uint8_t)(0u - s);
}

/* Corruptors, applied after building. */
static inline void apm_corrupt_checksum(uint8_t *t) { t[APM_CSUM_OFF] ^= 0xFF; }          /* sum is no longer 0 */
static inline void apm_set_len_field(uint8_t *t, uint32_t v) { apm_put32(t + 4, v); }     /* does NOT fix checksum */
static inline void apm_set_signature(uint8_t *t, const char sig[4]) { memcpy(t, sig, 4); }

static inline void apm_put_gas(uint8_t *p, uint8_t space, uint8_t bit_width, uint64_t addr)
{
	memset(p, 0, 12);
	p[0] = space;
	p[1] = bit_width;
	/* access size (p[3]) stays 0 = undefined; parsers must not rely on it */
	apm_put64(p + 4, addr);
}

/* ------------------------------------------------------------------------------------------ FADT */
struct apm_fadt_cfg {
	uint8_t  rev;                 /* header revision */
	uint32_t len;                 /* emitted AND declared length; < 116 is "short", > 276 is zero padded */
	uint32_t dsdt32;              /* DSDT pointer, 32-bit field */
	uint64_t x_dsdt;              /* X_DSDT (only if len >= 148) */
	uint16_t sci_int;
	uint32_t smi_cmd;             /* 0 = no SMI port (already in ACPI mode) */
	uint8_t  acpi_enable, acpi_disable;
	uint32_t pm1a_evt, pm1b_evt, pm1a_cnt, pm1b_cnt;   /* legacy 32-bit I/O port blocks */
	uint8_t  pm1_evt_len, pm1_cnt_len;
	uint32_t flags;
	uint8_t  reset_space;         /* GAS space id of RESET_REG */
	uint64_t reset_addr;
	uint8_t  reset_value;
	int      with_x;              /* fill the X_ GAS fields from the legacy values (needs len >= 244) */
	uint8_t  x_space;             /* space id used for the X_ PM1 GAS (APM_GAS_IO by default) */
	uint64_t x_pm1a_cnt;          /* override of the X_ PM1a_CNT address (0 = same as pm1a_cnt) */
	int      bad_checksum;
	int      bad_signature;       /* signature "FACX" instead of "FACP" */
};

/* ---- Golden scenarios OBSERVED on QEMU 11.1.2 (UEFI boot, 512M), from L01-W09's real serial logs
 * (agents/L01-W09/evidence/t031-fadt-s5/, ax_fadt_load decoded fields). Only fields that log shows are
 * observed; anything else is marked "assumed". The same q35 values came from KVM and TCG. */

/* `-machine q35`: FADT rev 3, 244 bytes, SCI 9, SMI_CMD 0xb2 (enable 0x02, disable 0x03), PM1a event 0x600 and
 * control 0x604 (lengths 4 and 2), FLAGS 0x84a5 (RESET_REG_SUP set), reset register I/O 0xcf9 value 0x0f, DSDT at
 * 0x1fe67000. ASSUMED (the log only shows the decoded result): the X_ GAS fields equal the legacy ports. */
static inline struct apm_fadt_cfg apm_fadt_q35_observed(void)
{
	struct apm_fadt_cfg c;

	memset(&c, 0, sizeof c);
	c.rev = 3;
	c.len = 244;
	c.dsdt32 = 0x1fe67000u;
	c.x_dsdt = 0x1fe67000u;
	c.sci_int = 9;
	c.smi_cmd = 0xb2;
	c.acpi_enable = 0x02;
	c.acpi_disable = 0x03;
	c.pm1a_evt = 0x600;
	c.pm1a_cnt = 0x604;
	c.pm1_evt_len = 4;
	c.pm1_cnt_len = 2;
	c.flags = 0x84a5;
	c.reset_space = APM_GAS_IO;
	c.reset_addr = 0xcf9;
	c.reset_value = 0x0f;
	c.with_x = 1;
	c.x_space = APM_GAS_IO;
	return c;
}

/* `-machine pc` (i440fx): FADT rev 1, 116 bytes (no X_ fields, no reset register), SCI 9, SMI_CMD 0xb2
 * (enable 0xf1, disable 0xf0), PM1a event 0xb000 and control 0xb004 (lengths 4 and 2), FLAGS 0x80a5
 * (RESET_REG_SUP clear), DSDT at 0x1fe67000. */
static inline struct apm_fadt_cfg apm_fadt_pc_observed(void)
{
	struct apm_fadt_cfg c = apm_fadt_q35_observed();

	c.rev = 1;
	c.len = 116;
	c.acpi_enable = 0xf1;
	c.acpi_disable = 0xf0;
	c.pm1a_evt = 0xb000;
	c.pm1a_cnt = 0xb004;
	c.flags = 0x80a5;
	c.reset_space = 0;
	c.reset_addr = 0;
	c.reset_value = 0;
	c.with_x = 0;
	return c;
}

/* The default is the observed q35 FADT (it used to be a guess; replaced from the real log). */
static inline struct apm_fadt_cfg apm_fadt_default(void)
{
	return apm_fadt_q35_observed();
}

static inline size_t apm_build_fadt(uint8_t *buf, size_t cap, const struct apm_fadt_cfg *c)
{
	uint8_t img[APM_FADT_MAX_LEN];
	size_t n;

	if (!buf || !c || c->len < APM_SDT_HDR_LEN || c->len > cap)
		return 0;
	memset(img, 0, sizeof img);
	apm_sdt_init(img, c->bad_signature ? "FACX" : "FACP", c->len, c->rev);
	apm_put32(img + APM_FADT_DSDT, c->dsdt32);
	apm_put16(img + APM_FADT_SCI_INT, c->sci_int);
	apm_put32(img + APM_FADT_SMI_CMD, c->smi_cmd);
	img[APM_FADT_ACPI_ENABLE] = c->acpi_enable;
	img[APM_FADT_ACPI_DISABLE] = c->acpi_disable;
	apm_put32(img + APM_FADT_PM1A_EVT, c->pm1a_evt);
	apm_put32(img + APM_FADT_PM1B_EVT, c->pm1b_evt);
	apm_put32(img + APM_FADT_PM1A_CNT, c->pm1a_cnt);
	apm_put32(img + APM_FADT_PM1B_CNT, c->pm1b_cnt);
	img[APM_FADT_PM1_EVT_LEN] = c->pm1_evt_len;
	img[APM_FADT_PM1_CNT_LEN] = c->pm1_cnt_len;
	apm_put32(img + APM_FADT_FLAGS, c->flags);
	apm_put_gas(img + APM_FADT_RESET_REG, c->reset_space, 8, c->reset_addr);
	img[APM_FADT_RESET_VALUE] = c->reset_value;
	if (c->with_x) {
		apm_put64(img + APM_FADT_X_DSDT, c->x_dsdt);
		apm_put_gas(img + APM_FADT_X_PM1A_EVT, c->x_space, (uint8_t)(c->pm1_evt_len * 8), c->pm1a_evt);
		if (c->pm1b_evt)
			apm_put_gas(img + APM_FADT_X_PM1B_EVT, c->x_space, (uint8_t)(c->pm1_evt_len * 8), c->pm1b_evt);
		apm_put_gas(img + APM_FADT_X_PM1A_CNT, c->x_space, (uint8_t)(c->pm1_cnt_len * 8),
			    c->x_pm1a_cnt ? c->x_pm1a_cnt : c->pm1a_cnt);
		if (c->pm1b_cnt)
			apm_put_gas(img + APM_FADT_X_PM1B_CNT, c->x_space, (uint8_t)(c->pm1_cnt_len * 8), c->pm1b_cnt);
	}
	n = c->len;
	memset(buf, 0, n);
	memcpy(buf, img, n < sizeof img ? n : sizeof img);   /* longer than the image: zero padding */
	apm_fix_checksum(buf, n);
	if (c->bad_checksum)
		apm_corrupt_checksum(buf);
	return n;
}

/* ------------------------------------------------------------------------------------------ DSDT */
/* How the `_S5_` sleep object is encoded for the value elements. */
enum apm_enc {
	APM_ENC_BYTE,      /* 0x0A vv       (BytePrefix)  */
	APM_ENC_WORD,      /* 0x0B vv vv    (WordPrefix)  */
	APM_ENC_DWORD,     /* 0x0C vv*4     (DWordPrefix) */
	APM_ENC_ZEROONE    /* 0x00 / 0x01   (ZeroOp / OneOp), values 0 or 1 only */
};

enum apm_s5_form {
	/* valid: parser must find it */
	APM_S5_OK,            /* 08 _S5_ 12 <len> 04 <a> <b> 00 00 */
	APM_S5_ROOT,          /* 08 5C _S5_ ...   (name written as \_S5_) */
	APM_S5_PKGLEN2,       /* two-byte (non-canonical) PkgLength: lead 0x40|(len&15), then len>>4 */
	/* invalid: parser must say "not found" and read nothing outside the table */
	APM_S5_NOT_PACKAGE,   /* Name(_S5_, 5): an integer, not a package */
	APM_S5_ABSENT,        /* no _S5_ at all (padding objects only) */
	APM_S5_IN_STRING,     /* "_S5_" appears only inside a String object, not preceded by NameOp */
	APM_S5_TRUNC_NAME,    /* table ends right after the _S5_ name bytes */
	APM_S5_TRUNC_PKGOP,   /* ... right after PackageOp 0x12 */
	APM_S5_TRUNC_PKGLEN,  /* ... right after PkgLength */
	APM_S5_TRUNC_NUMEL,   /* ... right after NumElements */
	APM_S5_TRUNC_ELEM,    /* ... inside the first element (after its prefix byte) */
	APM_S5_TRUNC_LAST,    /* ... one byte short of complete */
	/* ambiguous: see enum apm_found */
	APM_S5_BIG_PKGLEN,    /* PkgLength says 63 but the table ends sooner; elements themselves intact */
	APM_S5_BIG_NUMEL,     /* NumElements says 255 but only 4 are present; PkgLength correct */
	/* invalid, appended last */
	APM_S5_NO_NAMEOP      /* `_S5_ 12 <package>` preceded by 0x00 instead of NameOp 0x08: not a definition of _S5_ */
};

/* What a correct parser must answer. APM_FOUND_EITHER: the first two elements are intact, so a parser may
 * accept (and then must return slp_a/slp_b) or reject; what it must never do is read outside the table.
 * The ASan exact-size copy enforces the second part. */
enum apm_found { APM_FOUND_NO = 0, APM_FOUND_YES = 1, APM_FOUND_EITHER = 2 };

struct apm_expect {
	enum apm_found found;
	uint32_t slp_a, slp_b;     /* valid when found is YES or EITHER */
	const char *why;           /* short description for failure messages */
};

struct apm_dsdt_cfg {
	enum apm_s5_form form;
	enum apm_enc enc;
	uint32_t slp_a, slp_b;
	unsigned pad_before;       /* number of filler objects (Name(PADn, 1), 7 bytes each) before the _S5_ object */
};

static inline size_t apm_aml_val(uint8_t *p, enum apm_enc enc, uint32_t v)
{
	switch (enc) {
	case APM_ENC_BYTE:
		if (v > 0xFF) return 0;
		p[0] = 0x0A; p[1] = (uint8_t)v;
		return 2;
	case APM_ENC_WORD:
		if (v > 0xFFFF) return 0;
		p[0] = 0x0B; apm_put16(p + 1, (uint16_t)v);
		return 3;
	case APM_ENC_DWORD:
		p[0] = 0x0C; apm_put32(p + 1, v);
		return 5;
	case APM_ENC_ZEROONE:
		if (v > 1) return 0;
		p[0] = (uint8_t)v;
		return 1;
	}
	return 0;
}

/* The `_S5_` object observed in the real QEMU 11.1.2 DSDT, q35 and pc alike (offset 7905 of 8428 bytes on q35):
 * 08 5f 53 35 5f 12 06 04 00 00 00 00  = Name(_S5_, Package(4){0, 0, 0, 0}), all four elements ZeroOp, so
 * SLP_TYPa = SLP_TYPb = 0. A parser must accept this as FOUND with 0/0 (0 is a valid sleep type, not "absent"). */
static inline struct apm_dsdt_cfg apm_dsdt_q35_observed(void)
{
	struct apm_dsdt_cfg c = { APM_S5_OK, APM_ENC_ZEROONE, 0, 0, 0 };

	return c;
}

/* Builds a DSDT (header + AML). On success returns the length and fills *e (if non-NULL). */
static inline size_t apm_build_dsdt(uint8_t *buf, size_t cap, const struct apm_dsdt_cfg *c, struct apm_expect *e)
{
	uint8_t body[1024];
	size_t n = 0, name_end, pkgop_end, pkglen_end, numel_end, elem_end, i, cut = 0;
	size_t content_start, pkglen_pos = 0;
	size_t el_len, pl;
	uint8_t el[32];
	struct apm_expect ex = { APM_FOUND_YES, 0, 0, "valid _S5_" };

	if (!buf || !c || c->pad_before > 40)
		return 0;

	for (i = 0; i < c->pad_before; i++) {      /* Name(PADi, 1) */
		body[n++] = 0x08;
		memcpy(body + n, "PAD", 3); n += 3;
		body[n++] = (uint8_t)('0' + (i % 10));
		body[n++] = 0x0A; body[n++] = 0x01;
	}

	ex.slp_a = c->slp_a;
	ex.slp_b = c->slp_b;
	if (c->form == APM_S5_ABSENT) {
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "no _S5_ object" };
		goto done;
	}
	if (c->form == APM_S5_IN_STRING) {         /* Name(STR_, "_S5_"): 08 STR_ 0D "_S5_" 00 */
		body[n++] = 0x08; memcpy(body + n, "STR_", 4); n += 4;
		body[n++] = 0x0D; memcpy(body + n, "_S5_", 4); n += 4; body[n++] = 0x00;
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "_S5_ only inside a string" };
		goto done;
	}

	body[n++] = c->form == APM_S5_NO_NAMEOP ? 0x00 : 0x08;   /* NameOp (or, for the decoy, ZeroOp) */
	if (c->form == APM_S5_NO_NAMEOP)
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "_S5_ package without a NameOp" };
	if (c->form == APM_S5_ROOT)
		body[n++] = 0x5C;                   /* '\' */
	memcpy(body + n, "_S5_", 4); n += 4;
	name_end = n;

	if (c->form == APM_S5_NOT_PACKAGE) {
		body[n++] = 0x0A; body[n++] = 0x05;
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "_S5_ is an integer" };
		goto done;
	}

	/* elements: a, b, reserved 0, reserved 0 */
	el_len = apm_aml_val(el, c->enc, c->slp_a);
	if (!el_len) return 0;
	pl = apm_aml_val(el + el_len, c->enc, c->slp_b);
	if (!pl) return 0;
	el_len += pl;
	el[el_len++] = 0x00;
	el[el_len++] = 0x00;

	body[n++] = 0x12;                           /* PackageOp */
	pkgop_end = n;
	{
		size_t content = 1 + el_len;        /* NumElements byte + elements */

		if (c->form == APM_S5_PKGLEN2) {
			size_t total = content + 2; /* PkgLength counts its own bytes */

			pkglen_pos = n;
			body[n++] = (uint8_t)(0x40 | (total & 0x0F));
			body[n++] = (uint8_t)(total >> 4);
		} else {
			size_t total = content + 1;

			if (total > 63) return 0;
			pkglen_pos = n;
			body[n++] = (uint8_t)total;
		}
	}
	pkglen_end = n;
	body[n++] = c->form == APM_S5_BIG_NUMEL ? 0xFF : 0x04;
	numel_end = n;
	content_start = n;
	memcpy(body + n, el, el_len);
	n += el_len;
	elem_end = content_start + 1;               /* inside the first element: after its prefix byte */

	switch (c->form) {
	case APM_S5_TRUNC_NAME:   cut = name_end;   break;
	case APM_S5_TRUNC_PKGOP:  cut = pkgop_end;  break;
	case APM_S5_TRUNC_PKGLEN: cut = pkglen_end; break;
	case APM_S5_TRUNC_NUMEL:  cut = numel_end;  break;
	case APM_S5_TRUNC_ELEM:   cut = elem_end;   break;
	case APM_S5_TRUNC_LAST:   cut = n - 1;      break;
	case APM_S5_BIG_PKGLEN:
		body[pkglen_pos] = 63;
		ex = (struct apm_expect){ APM_FOUND_EITHER, c->slp_a, c->slp_b, "PkgLength beyond the table" };
		break;
	case APM_S5_BIG_NUMEL:
		ex = (struct apm_expect){ APM_FOUND_EITHER, c->slp_a, c->slp_b, "NumElements beyond the table" };
		break;
	default:
		break;
	}
	/* ACPI PM1 control: SLP_TYPx is bits 12:10, 3 bits wide, so an _S5_ value above 7 can never be written
	 * to the register. A table carrying one is not usable (spec expectation, ACPI 6.x section 4.8.3.2.1). */
	if (ex.found != APM_FOUND_NO && (c->slp_a > 7 || c->slp_b > 7))
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "SLP_TYP above 7 does not fit the 3-bit register field" };
	if (cut) {
		n = cut;
		ex = (struct apm_expect){ APM_FOUND_NO, 0, 0, "truncated _S5_ package" };
		if (c->form == APM_S5_TRUNC_ELEM && c->enc == APM_ENC_ZEROONE)
			return 0;                   /* a ZeroOp/OneOp element has no inside to cut into */
	}

done:
	if (APM_SDT_HDR_LEN + n > cap)
		return 0;
	apm_sdt_init(buf, "DSDT", (uint32_t)(APM_SDT_HDR_LEN + n), 2);
	memcpy(buf + APM_SDT_HDR_LEN, body, n);
	apm_fix_checksum(buf, APM_SDT_HDR_LEN + n);
	if (e)
		*e = ex;
	return APM_SDT_HDR_LEN + n;
}

/* Offset of the "_S5_" name inside the built DSDT, or -1. For golden-vector checks in tests. */
static inline int apm_find_s5(const uint8_t *t, size_t len)
{
	size_t i;

	for (i = APM_SDT_HDR_LEN; i + 4 <= len; i++)
		if (!memcmp(t + i, "_S5_", 4))
			return (int)i;
	return -1;
}
#endif
