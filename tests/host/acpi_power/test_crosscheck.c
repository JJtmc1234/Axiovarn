// SPDX-License-Identifier: MIT
/* MOCK cross-check: every synthetic table case from apm_tables.h is fed to the REAL parser
 * (ax_fadt_parse, ax_aml_find_s5, W01) and the answer is compared with what the builder says a correct
 * parser must answer (apm_expect, and for the FADT the fields predicted from the build config using the
 * ACPI spec offsets). Any disagreement is either a builder bug or a parser bug; it is printed as
 * "DISAGREE ..." and fails the test. Expectations are NOT adjusted to match the parser without checking
 * the ACPI spec; spec-derived rules are cited in the comments below.
 * AXSRC: kernel/acpi/acpi_fadt.c kernel/acpi/acpi_tables.c */
/* AXFLAGS: -Ikernel/acpi -DAX_FADT_NO_KERNEL */
#include <ax/boot.h>
#include "../../../kernel/acpi/acpi_fadt.h"
#include "apm_test.h"
#include "apm_tables.h"

/* stubs for the finder's kernel binding (unused here, the parsers read only the buffer they get) */
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
size_t ax_boot_memmap_count(void) { return 0; }
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { (void)i; return NULL; }
size_t ax_boot_memmap_dropped(void) { return 0; }
void printk(const char *f, ...) { (void)f; }

static int disagree;
#define DISAGREE(...) do { disagree++; apm_fail++; printf("  DISAGREE: "); printf(__VA_ARGS__); printf("\n"); } while (0)

static uint8_t buf[2048];

static int parse(const uint8_t *t, size_t n, struct ax_fadt_info *o)
{
	uint8_t *c = apm_exact_copy(t, n);
	int r = ax_fadt_parse(c, (u32)n, o);

	free(c);
	return r;
}

/* ---- FADT: fields predicted from the build config ---- */
static void fadt_ok(const char *name, const struct apm_fadt_cfg *c, uint32_t want_cnt, uint32_t want_evt, uint64_t want_dsdt)
{
	struct ax_fadt_info i;
	size_t n = apm_build_fadt(buf, sizeof buf, c);
	int r;

	if (!n) { DISAGREE("%s: builder refused", name); return; }
	r = parse(buf, n, &i);
	if (r != 0) { DISAGREE("%s: parser rejected a valid FADT (rc %d)", name, r); return; }
	if (i.sci_int != c->sci_int) DISAGREE("%s: sci_int %u != %u", name, i.sci_int, c->sci_int);
	if (i.smi_cmd != c->smi_cmd) DISAGREE("%s: smi_cmd 0x%x != 0x%x", name, i.smi_cmd, c->smi_cmd);
	if (i.acpi_enable != c->acpi_enable || i.acpi_disable != c->acpi_disable) DISAGREE("%s: acpi_enable/disable", name);
	if (i.pm1a_cnt_blk != want_cnt) DISAGREE("%s: pm1a_cnt 0x%x != 0x%x", name, i.pm1a_cnt_blk, want_cnt);
	if (i.pm1a_evt_blk != want_evt) DISAGREE("%s: pm1a_evt 0x%x != 0x%x", name, i.pm1a_evt_blk, want_evt);
	if (i.pm1b_cnt_blk != c->pm1b_cnt) DISAGREE("%s: pm1b_cnt 0x%x != 0x%x", name, i.pm1b_cnt_blk, c->pm1b_cnt);
	if (i.pm1b_evt_blk != c->pm1b_evt) DISAGREE("%s: pm1b_evt 0x%x != 0x%x", name, i.pm1b_evt_blk, c->pm1b_evt);
	if (i.pm1_evt_len != c->pm1_evt_len || i.pm1_cnt_len != c->pm1_cnt_len) DISAGREE("%s: pm1 lens", name);
	if (i.flags != c->flags) DISAGREE("%s: flags 0x%x != 0x%x", name, i.flags, c->flags);
	if (i.hw_reduced != !!(c->flags & APM_FADT_F_HW_REDUCED)) DISAGREE("%s: hw_reduced", name);
	if (i.dsdt_phys != want_dsdt) DISAGREE("%s: dsdt 0x%llx != 0x%llx", name, (unsigned long long)i.dsdt_phys, (unsigned long long)want_dsdt);
	if (i.revision != c->rev || i.length != c->len) DISAGREE("%s: revision/length", name);
	apm_pass++;
}

static void fadt_bad(const char *name, size_t n, int want)   /* want: expected rc, or 1 = any negative */
{
	struct ax_fadt_info i;
	int r = parse(buf, n, &i);

	if (want == 1 ? r >= 0 : r != want)
		DISAGREE("%s: parser rc %d, wanted %d", name, r, want);
	else
		apm_pass++;
}

static void cross_fadt(void)
{
	struct apm_fadt_cfg c = apm_fadt_default();
	size_t n;

	fadt_ok("default (= q35 observed)", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_pc_observed();
	fadt_ok("pc observed (rev 1, 116 bytes)", &c, 0xb004, 0xb000, 0x1fe67000u);
	{
		struct ax_fadt_info pi;

		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &pi) || pi.reset_supported)
			DISAGREE("pc observed: parser reports a reset register, QEMU pc has none");
		c = apm_fadt_q35_observed();
		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &pi) || !pi.reset_supported || pi.reset_value != 0x0f || pi.reset_reg.address != 0xcf9)
			DISAGREE("q35 observed: reset register (supported=%d value 0x%x)", pi.reset_supported, pi.reset_value);
	}
	/* the observed _S5_ bytes: typ 0/0 must be FOUND, a parser must not treat 0 as "absent" */
	{
		struct apm_dsdt_cfg dq = apm_dsdt_q35_observed();
		struct apm_expect x;
		uint8_t a = 0xEE, b = 0xEE;
		size_t dn = apm_build_dsdt(buf, sizeof buf, &dq, &x);
		uint8_t *cp = apm_exact_copy(buf, dn);
		int r = ax_aml_find_s5(cp, (u32)dn, &a, &b);

		free(cp);
		if (r != 0 || a != 0 || b != 0)
			DISAGREE("observed _S5_ (0/0): parser rc %d a=%u b=%u, must be found with 0/0", r, a, b);
		else
			apm_pass++;
	}

	c = apm_fadt_default(); c.pm1b_cnt = 0x608; c.pm1b_evt = 0x60c;
	fadt_ok("PM1b present", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.with_x = 0;
	fadt_ok("no X_ fields", &c, 0x604, 0x600, 0x1fe67000u);    /* X_DSDT absent -> legacy DSDT pointer (spec: X_DSDT is used when non-zero) */

	c = apm_fadt_default(); c.len = 116; c.rev = 1; c.with_x = 0;
	fadt_ok("ACPI 1.0 116 bytes", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.len = 300;
	fadt_ok("oversized, zero padded", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.x_dsdt = 0x123456789ull;
	fadt_ok("X_DSDT wins over DSDT", &c, 0x604, 0x600, 0x123456789ull);

	c = apm_fadt_default(); c.x_dsdt = 0;
	fadt_ok("X_DSDT zero -> DSDT", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.x_pm1a_cnt = 0x704;
	fadt_ok("X_ I/O PM1a_CNT differs from legacy", &c, 0x704, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.x_pm1a_cnt = 0x704; c.x_space = APM_GAS_MEM;
	fadt_ok("X_ in memory space is not a port", &c, 0x604, 0x600, 0x1fe67000u);

	c = apm_fadt_default(); c.flags |= APM_FADT_F_HW_REDUCED; c.pm1a_evt = 0; c.pm1a_cnt = 0; c.smi_cmd = 0;
	c.pm1_evt_len = 0; c.pm1_cnt_len = 0; c.with_x = 0;
	fadt_ok("hw-reduced, no PM1 ports", &c, 0, 0, 0x1fe67000u);

	/* reset register: supported only with the flag, an I/O or memory GAS, 8 bits, nonzero address */
	{
		struct ax_fadt_info i;

		c = apm_fadt_default();
		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &i) || !i.reset_supported || i.reset_reg.address != 0xcf9 || i.reset_value != 0x0f || i.reset_reg.space_id != 1)
			DISAGREE("reset reg: default (supported=%d addr=0x%llx val=0x%x)", i.reset_supported, (unsigned long long)i.reset_reg.address, i.reset_value);
		c.flags = 0;
		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &i) || i.reset_supported)
			DISAGREE("reset reg: flag clear but supported");
		c = apm_fadt_default(); c.reset_addr = 0;
		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &i) || i.reset_supported)
			DISAGREE("reset reg: zero address but supported");
		c = apm_fadt_default(); c.len = 116; c.with_x = 0;      /* ends before RESET_REG */
		n = apm_build_fadt(buf, sizeof buf, &c);
		if (parse(buf, n, &i) || i.reset_supported)
			DISAGREE("reset reg: table too short to hold it but supported");
	}

	/* rejects (ACPI: a table must have a valid signature, a checksum summing to 0, and a length that fits) */
	c = apm_fadt_default(); c.len = 100;
	n = apm_build_fadt(buf, sizeof buf, &c);
	fadt_bad("short FADT (100 bytes, ends before FLAGS)", n, AX_FADT_E_SHORT);
	c = apm_fadt_default(); c.bad_checksum = 1;
	n = apm_build_fadt(buf, sizeof buf, &c);
	fadt_bad("bad checksum", n, AX_FADT_E_SUM);
	c = apm_fadt_default(); c.bad_signature = 1;
	n = apm_build_fadt(buf, sizeof buf, &c);
	fadt_bad("bad signature", n, AX_FADT_E_SIG);
	c = apm_fadt_default();
	n = apm_build_fadt(buf, sizeof buf, &c);
	apm_set_len_field(buf, 0x7fffffffu);
	fadt_bad("length field 0x7fffffff", n, AX_FADT_E_LEN);
	apm_set_len_field(buf, (uint32_t)n + 1);
	fadt_bad("length field one past the buffer", n, AX_FADT_E_LEN);
	apm_build_fadt(buf, sizeof buf, &c);
	fadt_bad("buffer one byte short of the length field", n - 1, AX_FADT_E_LEN);
	fadt_bad("empty buffer", 0, 1);
	for (size_t k = 0; k < n; k++) {                              /* every truncation fails cleanly, ASan on exact copies */
		struct ax_fadt_info i;

		if (parse(buf, k, &i) >= 0) { DISAGREE("truncated FADT at %zu bytes accepted", k); break; }
	}
	apm_pass++;
}

/* ---- DSDT/_S5_ ---- */
static const char *form_name(int f)
{
	static const char *nm[] = { "OK", "ROOT", "PKGLEN2", "NOT_PACKAGE", "ABSENT", "IN_STRING", "TRUNC_NAME", "TRUNC_PKGOP",
				    "TRUNC_PKGLEN", "TRUNC_NUMEL", "TRUNC_ELEM", "TRUNC_LAST", "BIG_PKGLEN", "BIG_NUMEL", "NO_NAMEOP" };
	return nm[f];
}

static void cross_dsdt(void)
{
	static const char *enc_nm[] = { "byte", "word", "dword", "zero/one" };
	static const uint32_t pairs[][2] = { { 5, 5 }, { 0, 1 }, { 7, 3 }, { 0, 0 }, { 8, 5 }, { 5, 8 }, { 0x105, 5 } };
	static const unsigned pads[] = { 0, 1, 5, 20 };
	int cases = 0;

	for (int f = APM_S5_OK; f <= APM_S5_NO_NAMEOP; f++)
	for (int e = APM_ENC_BYTE; e <= APM_ENC_ZEROONE; e++)
	for (unsigned pi = 0; pi < sizeof pads / sizeof *pads; pi++)
	for (unsigned k = 0; k < sizeof pairs / sizeof *pairs; k++) {
		struct apm_dsdt_cfg c = { (enum apm_s5_form)f, (enum apm_enc)e, pairs[k][0], pairs[k][1], pads[pi] };
		struct apm_expect x;
		size_t n = apm_build_dsdt(buf, sizeof buf, &c, &x);
		uint8_t a = 0xEE, b = 0xEE;
		uint8_t *cp;
		int r;

		if (!n)
			continue;                      /* builder refuses combos that cannot be encoded */
		cases++;
		cp = apm_exact_copy(buf, n);
		r = ax_aml_find_s5(cp, (u32)n, &a, &b);
		free(cp);
		if (x.found == APM_FOUND_YES) {
			if (r != 0) DISAGREE("_S5_ %s/%s pad%u (%u,%u): parser rc %d, must find (%s)", form_name(f), enc_nm[e], pads[pi], pairs[k][0], pairs[k][1], r, x.why);
			else if (a != x.slp_a || b != x.slp_b) DISAGREE("_S5_ %s/%s pad%u: got (%u,%u) want (%u,%u)", form_name(f), enc_nm[e], pads[pi], a, b, x.slp_a, x.slp_b);
			else apm_pass++;
		} else if (x.found == APM_FOUND_NO) {
			if (r == 0) DISAGREE("_S5_ %s/%s pad%u (%u,%u): parser FOUND (%u,%u), must not (%s)", form_name(f), enc_nm[e], pads[pi], pairs[k][0], pairs[k][1], a, b, x.why);
			else if (a != 0xEE || b != 0xEE) DISAGREE("_S5_ %s/%s: outputs touched on failure", form_name(f), enc_nm[e]);
			else apm_pass++;
		} else {                                     /* EITHER: accept with the right values, or reject untouched */
			if (r == 0 && (a != x.slp_a || b != x.slp_b)) DISAGREE("_S5_ %s/%s: accepted with wrong values (%u,%u)", form_name(f), enc_nm[e], a, b);
			else if (r != 0 && (a != 0xEE || b != 0xEE)) DISAGREE("_S5_ %s/%s: outputs touched on failure", form_name(f), enc_nm[e]);
			else apm_pass++;
		}
	}
	printf("  DSDT cases compared: %d\n", cases);

	/* table-level rejects around an otherwise valid _S5_ */
	{
		struct apm_dsdt_cfg c = { APM_S5_OK, APM_ENC_BYTE, 5, 5, 2 };
		struct apm_expect x;
		size_t n = apm_build_dsdt(buf, sizeof buf, &c, &x);
		uint8_t a = 0xEE, b = 0xEE, *cp;
		int r;

		apm_corrupt_checksum(buf);
		cp = apm_exact_copy(buf, n); r = ax_aml_find_s5(cp, (u32)n, &a, &b); free(cp);
		if (r == 0) DISAGREE("DSDT with bad checksum accepted"); else apm_pass++;
		apm_build_dsdt(buf, sizeof buf, &c, &x);
		apm_set_signature(buf, "DSDX");
		apm_fix_checksum(buf, n);
		cp = apm_exact_copy(buf, n); r = ax_aml_find_s5(cp, (u32)n, &a, &b); free(cp);
		if (r == 0) DISAGREE("DSDT with bad signature accepted"); else apm_pass++;
		apm_build_dsdt(buf, sizeof buf, &c, &x);
		apm_set_len_field(buf, (uint32_t)n + 1);
		apm_fix_checksum(buf, n);
		cp = apm_exact_copy(buf, n); r = ax_aml_find_s5(cp, (u32)n, &a, &b); free(cp);
		if (r == 0) DISAGREE("DSDT with length field past the buffer accepted"); else apm_pass++;
		apm_build_dsdt(buf, sizeof buf, &c, &x);
		apm_set_len_field(buf, 0x7fffffffu);
		cp = apm_exact_copy(buf, n); r = ax_aml_find_s5(cp, (u32)n, &a, &b); free(cp);
		if (r == 0) DISAGREE("DSDT with huge length field accepted"); else apm_pass++;
		for (size_t k = 0; k < n; k++) {             /* every truncation of the whole table */
			apm_build_dsdt(buf, sizeof buf, &c, &x);
			cp = apm_exact_copy(buf, k); r = ax_aml_find_s5(cp, (u32)k, &a, &b); free(cp);
			if (r == 0) { DISAGREE("DSDT cut to %zu of %zu bytes accepted", k, n); break; }
		}
		apm_pass++;
	}
}

int main(void)
{
	APM_BEGIN("builders vs real parser (ax_fadt_parse, ax_aml_find_s5)");
	cross_fadt();
	cross_dsdt();
	printf("  disagreements: %d\n", disagree);
	return APM_END();
}
