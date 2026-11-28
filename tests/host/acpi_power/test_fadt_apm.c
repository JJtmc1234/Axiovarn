/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/acpi/acpi_fadt.c kernel/acpi/acpi_tables.c */
/* AXFLAGS: -DAX_FADT_NO_KERNEL -Ikernel/acpi */
/* MOCK: kernel/acpi/acpi_fadt.c against the shared builders (apm_tables.h, owner L01-W04). Every table is
 * handed over as an exact-size heap copy. The expectations come from the builder (apm_expect), not from the
 * parser. */
#include <sys/prctl.h>
/* Core dumps must never happen: dumpable off before main (execve resets it, ulimit alone is not enough). */
__attribute__((constructor)) static void axt_nodump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }
#include <ax/types.h>
#include "apm_test.h"
#include "apm_tables.h"
#include "acpi_fadt.h"

int main(void)
{
	uint8_t buf[512];
	struct ax_fadt_info fi;
	size_t n, k;
	unsigned form, enc, a, b, pad;

	APM_BEGIN("fadt_apm");

	/* default FADT: every field the builder wrote must come back */
	{
		struct apm_fadt_cfg c = apm_fadt_default();
		unsigned char *t;

		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.sci_int, c.sci_int);
		CHECK_EQ(fi.smi_cmd, c.smi_cmd);
		CHECK_EQ(fi.acpi_enable, c.acpi_enable);
		CHECK_EQ(fi.acpi_disable, c.acpi_disable);
		CHECK_EQ(fi.pm1a_evt_blk, c.pm1a_evt);
		CHECK_EQ(fi.pm1a_cnt_blk, c.pm1a_cnt);
		CHECK_EQ(fi.pm1b_cnt_blk, 0);
		CHECK_EQ(fi.pm1_evt_len, 4);
		CHECK_EQ(fi.pm1_cnt_len, 2);
		CHECK_EQ(fi.flags, c.flags);
		CHECK_EQ(fi.reset_supported, 1);
		CHECK_EQ(fi.reset_reg.space_id, APM_GAS_IO);
		CHECK_EQ(fi.reset_reg.address, c.reset_addr);
		CHECK_EQ(fi.reset_value, c.reset_value);   /* builder default 0x0f = value observed on real QEMU 11.1.2 q35 (W09 serial log); pc (rev 1) has none, checked below */
		CHECK_EQ(fi.dsdt_phys, c.x_dsdt);
		free(t);
	}
	/* PM1b blocks, hw-reduced, X_ in memory space (must fall back to legacy), no X_ at all */
	{
		struct apm_fadt_cfg c = apm_fadt_default();
		unsigned char *t;

		c.pm1b_evt = 0x610; c.pm1b_cnt = 0x614;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.pm1b_evt_blk, 0x610); CHECK_EQ(fi.pm1b_cnt_blk, 0x614);
		free(t);

		c = apm_fadt_default(); c.x_space = APM_GAS_MEM; c.x_pm1a_cnt = 0x800;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.pm1a_cnt_blk, c.pm1a_cnt);
		free(t);

		c = apm_fadt_default(); c.x_pm1a_cnt = 0x704;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.pm1a_cnt_blk, 0x704);                /* X_ I/O wins over legacy */
		free(t);

		c = apm_fadt_default(); c.with_x = 0; c.len = 116; c.rev = 1;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.pm1a_cnt_blk, c.pm1a_cnt);
		CHECK_EQ(fi.dsdt_phys, c.dsdt32);
		CHECK_EQ(fi.reset_supported, 0);
		free(t);

		c = apm_fadt_default(); c.flags = APM_FADT_F_HW_REDUCED; c.pm1a_evt = c.pm1a_cnt = 0;
		c.pm1_evt_len = c.pm1_cnt_len = 0; c.smi_cmd = 0; c.with_x = 0;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		CHECK_EQ(fi.hw_reduced, 1); CHECK_EQ(fi.reset_supported, 0); CHECK_EQ(fi.pm1a_cnt_blk, 0);
		free(t);
	}
	/* FADT faults */
	{
		struct apm_fadt_cfg c = apm_fadt_default();
		unsigned char *t;

		c.bad_checksum = 1;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), AX_FADT_E_SUM);
		free(t);
		c = apm_fadt_default(); c.bad_signature = 1;
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), AX_FADT_E_SIG);
		free(t);
		for (k = 0; k < 116; k++) {                       /* declared short: builder emits that length */
			c = apm_fadt_default(); c.len = (uint32_t)k;
			n = apm_build_fadt(buf, sizeof buf, &c);
			if (!n) continue;
			t = apm_exact_copy(buf, n);
			CHECK(ax_fadt_parse(t, (u32)n, &fi) < 0);
			free(t);
		}
		c = apm_fadt_default();
		n = apm_build_fadt(buf, sizeof buf, &c);
		for (k = 0; k < n; k++) {                         /* good table, buffer cut short */
			t = apm_exact_copy(buf, k);
			CHECK(ax_fadt_parse(t, (u32)k, &fi) < 0);
			free(t);
		}
		c = apm_fadt_default(); c.len = 276;              /* oversized: zero padded, still valid */
		n = apm_build_fadt(buf, sizeof buf, &c);
		t = apm_exact_copy(buf, n);
		CHECK_EQ(ax_fadt_parse(t, (u32)n, &fi), 0);
		free(t);
	}
	/* _S5_: every form x encoding x value pair x padding */
	for (form = 0; form <= APM_S5_BIG_NUMEL; form++)
		for (enc = 0; enc <= APM_ENC_ZEROONE; enc++)
			for (a = 0; a < 8; a++)
				for (b = 0; b < 8; b++)
					for (pad = 0; pad < 40; pad += 13) {
						struct apm_dsdt_cfg c = { (enum apm_s5_form)form, (enum apm_enc)enc, a, b, pad };
						struct apm_expect e;
						unsigned char *t;
						u8 ra = 0xEE, rb = 0xEE;
						int r;

						if (enc == APM_ENC_ZEROONE && (a > 1 || b > 1)) continue;
						n = apm_build_dsdt(buf, sizeof buf, &c, &e);
						if (!n) continue;
						t = apm_exact_copy(buf, n);
						r = ax_aml_find_s5(t, (u32)n, &ra, &rb);
						free(t);
						if (e.found == APM_FOUND_YES) {
							CHECK_EQ(r, 0);
							CHECK_EQ(ra, e.slp_a); CHECK_EQ(rb, e.slp_b);
						} else if (e.found == APM_FOUND_NO) {
							CHECK(r < 0);
							CHECK_EQ(ra, 0xEE); CHECK_EQ(rb, 0xEE);
						} else if (r == 0) {
							CHECK_EQ(ra, e.slp_a); CHECK_EQ(rb, e.slp_b);
						}
					}
	/* values the hardware field cannot hold (above 7) are rejected even though the AML is well formed */
	{
		struct apm_dsdt_cfg c = { APM_S5_OK, APM_ENC_BYTE, 8, 0, 0 };
		struct apm_expect e;
		unsigned char *t;
		u8 ra = 0xEE, rb = 0xEE;

		n = apm_build_dsdt(buf, sizeof buf, &c, &e);
		t = apm_exact_copy(buf, n);
		CHECK(ax_aml_find_s5(t, (u32)n, &ra, &rb) < 0 && ra == 0xEE);
		free(t);
		c.enc = APM_ENC_DWORD; c.slp_a = 5; c.slp_b = 0x10000;
		n = apm_build_dsdt(buf, sizeof buf, &c, &e);
		t = apm_exact_copy(buf, n);
		CHECK(ax_aml_find_s5(t, (u32)n, &ra, &rb) < 0 && rb == 0xEE);
		free(t);
	}
	return APM_END();
}

/* Stubs for acpi_tables.c, which is linked only so the loader symbols resolve. */
#include <ax/boot.h>
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
size_t ax_boot_memmap_count(void) { return 0; }
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { (void)i; return NULL; }
size_t ax_boot_memmap_dropped(void) { return 0; }
void printk(const char *f, ...) { (void)f; }
