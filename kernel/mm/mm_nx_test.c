/* SPDX-License-Identifier: GPL-3.0-only */
/* mm_nx: boot-time check that NX is really in effect. Owner: L04-W14.
 * Output follows docs/DECISIONS.md: AXV-TEST BEGIN/PASS|FAIL|SKIP/END on the console. */
#include <stdint.h>
#include <ax/mm_nx_test.h>
#include <ax/mm_cpu.h>
#include <ax/paging.h>
#include <ax/pmm.h>
#include <ax/printk.h>

#define SUITE "mm_nx"
#define MSR_EFER 0xC0000080u
#define EFER_NXE (1ull << 11)
#define PTE_P    1ull
#define PTE_PS   (1ull << 7)
#define PTE_NX_BIT (1ull << 63)
#define PTE_ADDR 0x000FFFFFFFFFF000ull

/* Spare kernel VA for the test pages: the top 2 pages of the MMIO region (ax/paging.h layout),
 * never handed out by the MMIO mapper in practice (it allocates from the bottom). */
#define TEST_VA_NX   (AX_MMIO_BASE + AX_MMIO_SIZE - 2 * AX_PAGE_SIZE)
#define TEST_VA_EXEC (AX_MMIO_BASE + AX_MMIO_SIZE - 1 * AX_PAGE_SIZE)

static int pass, fail, skip;

static void result(const char *name, int ok)
{
	printk("AXV-TEST %s " SUITE ".%s\n", ok ? "PASS" : "FAIL", name);
	if (ok) pass++; else fail++;
}
static void skipped(const char *name)
{
	printk("AXV-TEST SKIP " SUITE ".%s\n", name);
	skip++;
}

static uint64_t rdmsr_efer(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_EFER));
	return ((uint64_t)hi << 32) | lo;
}

/* Raw leaf PTE for virt in the current address space via the HHDM, or 0 if not a present
 * 4 KiB leaf (huge pages are reported as 0 too: the test pages are mapped 4 KiB). */
static uint64_t raw_pte(uint64_t virt)
{
	uint64_t tab = ax_cr3_read() & PTE_ADDR;
	int shift;

	for (shift = 39; shift >= 12; shift -= 9) {
		const uint64_t *t = ax_phys_to_virt(tab);
		uint64_t e = t[(virt >> shift) & 0x1FF];

		if (!(e & PTE_P))
			return 0;
		if (shift == 12)
			return e;
		if (e & PTE_PS)
			return 0;
		tab = e & PTE_ADDR;
	}
	return 0;
}

int ax_mm_nx_selftest(void)
{
	const struct ax_mm_cpu_caps *caps = ax_mm_cpu_caps();
	struct ax_aspace *as = ax_aspace_kernel();
	uint64_t phys;
	uint32_t flags;
	uint64_t pte;
	int rc;

	pass = fail = skip = 0;
	printk("AXV-TEST BEGIN " SUITE "\n");

	if (!caps->nx) {
		printk("mm_nx: CPU reports no NX (CPUID 80000001h EDX[20]); NX checks skipped\n");
		skipped("efer_nxe");
		skipped("pte_nx_bit_set");
		goto exec_case;
	}
	result("efer_nxe", (rdmsr_efer() & EFER_NXE) != 0);
	result("mm_cpu_nx_flag", ax_mm_cpu_nx());

	rc = ax_map_alloc(as, TEST_VA_NX, AX_PAGE_SIZE, AX_MAP_WRITE);
	result("map_noexec_ok", rc == 0);
	if (rc == 0) {
		result("translate_noexec_flag", ax_translate(as, TEST_VA_NX, &phys, &flags) == 0 &&
		       !(flags & AX_MAP_EXEC));
		pte = raw_pte(TEST_VA_NX);
		result("pte_nx_bit_set", pte != 0 && (pte & PTE_NX_BIT) != 0);
		ax_unmap(as, TEST_VA_NX, AX_PAGE_SIZE);
		result("unmapped_after", ax_translate(as, TEST_VA_NX, &phys, &flags) != 0);
	} else {
		skipped("translate_noexec_flag");
		skipped("pte_nx_bit_set");
	}

exec_case:
	/* An EXEC (read-only) mapping must report EXEC and, with NX supported, have bit 63 clear. */
	rc = ax_map_alloc(as, TEST_VA_EXEC, AX_PAGE_SIZE, AX_MAP_EXEC);
	result("map_exec_ok", rc == 0);
	if (rc == 0) {
		result("translate_exec_flag", ax_translate(as, TEST_VA_EXEC, &phys, &flags) == 0 &&
		       (flags & AX_MAP_EXEC) != 0);
		if (caps->nx) {
			pte = raw_pte(TEST_VA_EXEC);
			result("pte_nx_bit_clear_for_exec", pte != 0 && !(pte & PTE_NX_BIT));
		} else {
			skipped("pte_nx_bit_clear_for_exec");
		}
		ax_unmap(as, TEST_VA_EXEC, AX_PAGE_SIZE);
	}

	printk("AXV-TEST END " SUITE " pass=%d fail=%d skip=%d\n", pass, fail, skip);
	return fail;
}
