// SPDX-License-Identifier: MIT
/* MOCK self-test of the synthetic ACPI table builders (apm_tables.h). The expected values here are
 * written out by hand from the ACPI spec layout (golden vectors), NOT derived by calling the builder's
 * own helpers, so a wrong builder is caught. W01/W02/W03 tests rely on these tables being right. */
#include <stdlib.h>
#include "apm_test.h"
#include "apm_tables.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | (uint32_t)rd16(p + 2) << 16; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static uint8_t buf[2048];

static size_t dsdt(enum apm_s5_form f, enum apm_enc e, uint32_t a, uint32_t b, unsigned pad, struct apm_expect *x)
{
	struct apm_dsdt_cfg c = { f, e, a, b, pad };

	return apm_build_dsdt(buf, sizeof buf, &c, x);
}

/* body of the DSDT (after the 36-byte header) equals the given bytes */
#define BODY_IS(n, ...) do { static const uint8_t g[] = { __VA_ARGS__ }; \
	CHECK_EQ((n) - APM_SDT_HDR_LEN, sizeof g); \
	CHECK(((n) - APM_SDT_HDR_LEN == sizeof g) && !memcmp(buf + APM_SDT_HDR_LEN, g, sizeof g)); } while (0)

int main(void)
{
	APM_BEGIN("acpi_power builders");
	struct apm_expect x;
	size_t n;

	/* ---- FADT, default (rev 3, 244 bytes) ---- */
	struct apm_fadt_cfg fc = apm_fadt_default();
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 244);
	CHECK(!memcmp(buf, "FACP", 4));
	CHECK_EQ(rd32(buf + 4), 244);
	CHECK_EQ(buf[8], 3);
	CHECK_EQ(apm_sum8(buf, n), 0);
	CHECK_EQ(rd32(buf + 40), 0x1fe67000u);          /* DSDT */
	CHECK_EQ(rd16(buf + 46), 9);                    /* SCI_INT */
	CHECK_EQ(rd32(buf + 48), 0xb2);                 /* SMI_CMD */
	CHECK_EQ(buf[52], 0x02);                        /* ACPI_ENABLE (QEMU q35) */
	CHECK_EQ(buf[53], 0x03);                        /* ACPI_DISABLE (QEMU q35) */
	CHECK_EQ(rd32(buf + 56), 0x600);                /* PM1a_EVT_BLK */
	CHECK_EQ(rd32(buf + 60), 0);                    /* PM1b_EVT_BLK */
	CHECK_EQ(rd32(buf + 64), 0x604);                /* PM1a_CNT_BLK */
	CHECK_EQ(rd32(buf + 68), 0);                    /* PM1b_CNT_BLK */
	CHECK_EQ(buf[88], 4);                           /* PM1_EVT_LEN */
	CHECK_EQ(buf[89], 2);                           /* PM1_CNT_LEN */
	CHECK_EQ(rd32(buf + 112), 0x84a5);              /* FLAGS observed on q35, bit 10 = RESET_REG_SUP */
	CHECK_EQ(buf[116], 1);                          /* RESET_REG space = I/O */
	CHECK_EQ(buf[117], 8);                          /* bit width */
	CHECK_EQ(rd64(buf + 120), 0xcf9);               /* RESET_REG address */
	CHECK_EQ(buf[128], 0x0f);                       /* RESET_VALUE observed on q35 */
	CHECK_EQ(rd64(buf + 140), 0x1fe67000u);         /* X_DSDT */
	CHECK_EQ(buf[172], 1);                          /* X_PM1a_CNT_BLK: I/O */
	CHECK_EQ(buf[173], 16);                         /* 2 bytes -> 16 bits */
	CHECK_EQ(rd64(buf + 176), 0x604);
	CHECK_EQ(buf[184 + 4] | buf[184 + 5], 0);       /* X_PM1b_CNT absent when pm1b_cnt is 0 */

	/* variants: PM1b present, X fields off, X address differs from legacy, HW_REDUCED, mem-space X */
	fc.pm1b_cnt = 0x608; fc.pm1b_evt = 0x60c;
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(rd32(buf + 68), 0x608);
	CHECK_EQ(rd64(buf + 188), 0x608);
	CHECK_EQ(rd64(buf + 164), 0x60c);
	CHECK_EQ(apm_sum8(buf, n), 0);
	fc = apm_fadt_default(); fc.with_x = 0;
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(rd64(buf + 176), 0);
	CHECK_EQ(rd64(buf + 140), 0);
	fc = apm_fadt_default(); fc.x_pm1a_cnt = 0x1234; fc.x_space = APM_GAS_MEM;
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(buf[172], 0);
	CHECK_EQ(rd64(buf + 176), 0x1234);
	CHECK_EQ(rd32(buf + 64), 0x604);                /* legacy field unchanged: parser must choose */
	fc = apm_fadt_default(); fc.flags |= 1u << 20;
	apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(rd32(buf + 112), 0x84a5u | (1u << 20));

	/* ---- golden scenarios observed on QEMU 11.1.2 (values typed from W09's real serial logs) ---- */
	fc = apm_fadt_q35_observed();
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 244); CHECK_EQ(buf[8], 3); CHECK_EQ(rd16(buf + 46), 9); CHECK_EQ(rd32(buf + 48), 0xb2);
	CHECK_EQ(buf[52], 0x02); CHECK_EQ(buf[53], 0x03);
	CHECK_EQ(rd32(buf + 56), 0x600); CHECK_EQ(rd32(buf + 64), 0x604); CHECK_EQ(buf[88], 4); CHECK_EQ(buf[89], 2);
	CHECK_EQ(rd32(buf + 112), 0x84a5); CHECK_EQ(buf[116], 1); CHECK_EQ(rd64(buf + 120), 0xcf9); CHECK_EQ(buf[128], 0x0f);
	CHECK_EQ(rd32(buf + 40), 0x1fe67000u); CHECK_EQ(apm_sum8(buf, n), 0);
	fc = apm_fadt_pc_observed();
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 116); CHECK_EQ(buf[8], 1); CHECK_EQ(rd32(buf + 4), 116); CHECK_EQ(rd32(buf + 48), 0xb2);
	CHECK_EQ(buf[52], 0xf1); CHECK_EQ(buf[53], 0xf0);
	CHECK_EQ(rd32(buf + 56), 0xb000); CHECK_EQ(rd32(buf + 64), 0xb004); CHECK_EQ(buf[88], 4); CHECK_EQ(buf[89], 2);
	CHECK_EQ(rd32(buf + 112), 0x80a5); CHECK_EQ((rd32(buf + 112) >> 10) & 1, 0);   /* no RESET_REG_SUP */
	CHECK_EQ(apm_sum8(buf, n), 0);
	{
		struct apm_dsdt_cfg dq = apm_dsdt_q35_observed();
		n = apm_build_dsdt(buf, sizeof buf, &dq, &x);
		BODY_IS(n, 0x08, 0x5f, 0x53, 0x35, 0x5f, 0x12, 0x06, 0x04, 0x00, 0x00, 0x00, 0x00);   /* as seen in the q35 and pc DSDT */
		CHECK_EQ(x.found, APM_FOUND_YES); CHECK_EQ(x.slp_a, 0); CHECK_EQ(x.slp_b, 0);
	}

	/* ---- FADT fault knobs ---- */
	fc = apm_fadt_default(); fc.len = 116; fc.rev = 1; fc.with_x = 0;      /* ACPI 1.0 size, no X fields */
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 116); CHECK_EQ(rd32(buf + 4), 116); CHECK_EQ(apm_sum8(buf, n), 0);
	fc = apm_fadt_default(); fc.len = 100;                                  /* short: ends before FLAGS */
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 100); CHECK_EQ(rd32(buf + 4), 100); CHECK_EQ(apm_sum8(buf, n), 0);
	fc = apm_fadt_default(); fc.len = 20;                                   /* shorter than a header: refused */
	CHECK_EQ(apm_build_fadt(buf, sizeof buf, &fc), 0);
	fc = apm_fadt_default(); fc.len = 300;                                  /* oversized, zero padded */
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK_EQ(n, 300); CHECK_EQ(apm_sum8(buf, n), 0); CHECK_EQ(buf[299], 0);
	fc = apm_fadt_default(); fc.bad_checksum = 1;
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK(apm_sum8(buf, n) != 0);
	fc = apm_fadt_default(); fc.bad_signature = 1;
	n = apm_build_fadt(buf, sizeof buf, &fc);
	CHECK(!memcmp(buf, "FACX", 4)); CHECK_EQ(apm_sum8(buf, n), 0);
	fc = apm_fadt_default();
	CHECK_EQ(apm_build_fadt(buf, 243, &fc), 0);                             /* cap too small, nothing claimed */
	apm_build_fadt(buf, sizeof buf, &fc);
	apm_set_len_field(buf, 0x7fffffffu);
	CHECK_EQ(rd32(buf + 4), 0x7fffffffu);

	/* ---- DSDT golden vectors ---- (header is 36 bytes, checked below) */
	n = dsdt(APM_S5_OK, APM_ENC_BYTE, 5, 5, 0, &x);
	CHECK(!memcmp(buf, "DSDT", 4)); CHECK_EQ(rd32(buf + 4), n); CHECK_EQ(apm_sum8(buf, n), 0);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_YES); CHECK_EQ(x.slp_a, 5); CHECK_EQ(x.slp_b, 5);
	n = dsdt(APM_S5_OK, APM_ENC_BYTE, 7, 3, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x07, 0x0A, 0x03, 0x00, 0x00);
	CHECK_EQ(x.slp_a, 7); CHECK_EQ(x.slp_b, 3);
	n = dsdt(APM_S5_OK, APM_ENC_WORD, 0x0105, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x0A, 0x04, 0x0B, 0x05, 0x01, 0x0B, 0x05, 0x00, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_NO);                /* 0x0105 does not fit SLP_TYP's 3 bits */
	n = dsdt(APM_S5_OK, APM_ENC_WORD, 5, 3, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x0A, 0x04, 0x0B, 0x05, 0x00, 0x0B, 0x03, 0x00, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_YES); CHECK_EQ(x.slp_a, 5); CHECK_EQ(x.slp_b, 3);
	n = dsdt(APM_S5_OK, APM_ENC_DWORD, 0x00010005u, 5, 0, &x);
	CHECK_EQ(x.found, APM_FOUND_NO);                /* too wide for SLP_TYP */
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x0E, 0x04, 0x0C, 0x05, 0x00, 0x01, 0x00, 0x0C, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00);
	n = dsdt(APM_S5_OK, APM_ENC_ZEROONE, 0, 1, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x00, 0x01, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_YES); CHECK_EQ(x.slp_a, 0); CHECK_EQ(x.slp_b, 1);
	CHECK_EQ(dsdt(APM_S5_OK, APM_ENC_ZEROONE, 5, 0, 0, &x), 0);            /* 5 does not fit ZeroOp/OneOp */
	CHECK_EQ(dsdt(APM_S5_OK, APM_ENC_BYTE, 256, 0, 0, &x), 0);
	CHECK_EQ(dsdt(APM_S5_OK, APM_ENC_WORD, 0x10000, 0, 0, &x), 0);
	n = dsdt(APM_S5_ROOT, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, 0x5C, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_YES);
	n = dsdt(APM_S5_PKGLEN2, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x49, 0x00, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);   /* len 9: 0x40|9, 0x00 */
	CHECK_EQ(x.found, APM_FOUND_YES);

	/* padding before the object */
	n = dsdt(APM_S5_OK, APM_ENC_BYTE, 5, 5, 2, &x);
	BODY_IS(n, 0x08, 'P', 'A', 'D', '0', 0x0A, 0x01, 0x08, 'P', 'A', 'D', '1', 0x0A, 0x01,
		0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(apm_find_s5(buf, n), 36 + 14 + 1);

	/* ---- DSDT invalid forms ---- */
	n = dsdt(APM_S5_NOT_PACKAGE, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x0A, 0x05);
	CHECK_EQ(x.found, APM_FOUND_NO);
	n = dsdt(APM_S5_ABSENT, APM_ENC_BYTE, 5, 5, 1, &x);
	BODY_IS(n, 0x08, 'P', 'A', 'D', '0', 0x0A, 0x01);
	CHECK_EQ(x.found, APM_FOUND_NO); CHECK_EQ(apm_find_s5(buf, n), -1);
	n = dsdt(APM_S5_ABSENT, APM_ENC_BYTE, 5, 5, 0, &x);
	CHECK_EQ(n, APM_SDT_HDR_LEN); CHECK_EQ(apm_sum8(buf, n), 0);          /* empty AML is a legal DSDT */
	n = dsdt(APM_S5_IN_STRING, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, 'S', 'T', 'R', '_', 0x0D, '_', 'S', '5', '_', 0x00);
	CHECK_EQ(x.found, APM_FOUND_NO);
	n = dsdt(APM_S5_TRUNC_NAME, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_'); CHECK_EQ(x.found, APM_FOUND_NO);
	n = dsdt(APM_S5_TRUNC_PKGOP, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12);
	n = dsdt(APM_S5_TRUNC_PKGLEN, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08);
	n = dsdt(APM_S5_TRUNC_NUMEL, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04);
	n = dsdt(APM_S5_TRUNC_ELEM, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A);
	n = dsdt(APM_S5_TRUNC_ELEM, APM_ENC_DWORD, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x0E, 0x04, 0x0C);
	CHECK_EQ(dsdt(APM_S5_TRUNC_ELEM, APM_ENC_ZEROONE, 0, 1, 0, &x), 0);
	n = dsdt(APM_S5_TRUNC_LAST, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00);
	CHECK_EQ(x.found, APM_FOUND_NO); CHECK_EQ(apm_sum8(buf, n), 0);        /* header and checksum stay valid */
	n = dsdt(APM_S5_BIG_PKGLEN, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 63, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_EITHER); CHECK_EQ(x.slp_a, 5);
	n = dsdt(APM_S5_BIG_NUMEL, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x08, '_', 'S', '5', '_', 0x12, 0x08, 0xFF, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_EITHER);
	n = dsdt(APM_S5_NO_NAMEOP, APM_ENC_BYTE, 5, 5, 0, &x);
	BODY_IS(n, 0x00, '_', 'S', '5', '_', 0x12, 0x08, 0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00);
	CHECK_EQ(x.found, APM_FOUND_NO);
	CHECK_EQ(dsdt(APM_S5_OK, APM_ENC_BYTE, 5, 5, 41, &x), 0);              /* pad_before capped */

	/* ---- bounds: exact-size buffers (ASan catches any write past cap), cap-1 is refused ---- */
	for (int form = APM_S5_OK; form <= APM_S5_NO_NAMEOP; form++) {
		struct apm_dsdt_cfg c = { (enum apm_s5_form)form, APM_ENC_BYTE, 5, 5, 3 };
		size_t full = apm_build_dsdt(buf, sizeof buf, &c, &x);
		uint8_t *exact;

		CHECK(full > 0);
		exact = malloc(full);
		CHECK_EQ(apm_build_dsdt(exact, full, &c, &x), full);
		CHECK_EQ(apm_build_dsdt(exact, full - 1, &c, &x), 0);
		free(exact);
	}
	fc = apm_fadt_default();
	{
		uint8_t *exact = malloc(244);

		CHECK_EQ(apm_build_fadt(exact, 244, &fc), 244);
		free(exact);
	}

	/* apm_exact_copy keeps content and size */
	n = dsdt(APM_S5_OK, APM_ENC_BYTE, 5, 5, 0, &x);
	uint8_t *cp = apm_exact_copy(buf, n);
	CHECK(!memcmp(cp, buf, n));
	free(cp);

	return APM_END();
}
