/* Early mm bring-up and boot-time self-check. See ax/mm.h. Owner: L04-W06. */
#include <ax/mm.h>
#include <ax/boot.h>
#include <ax/memmap.h>
#include <ax/early_alloc.h>
#include <ax/mmio.h>
#include <ax/paging.h>
#include <ax/log.h>

int ax_mm_early_init(void)
{
	const struct ax_boot_info *bi = ax_boot_info();
	static struct ax_region regions[AX_MEMMAP_MAX_COPY];
	uint64_t max_end = 0;

	if (!bi->hhdm_offset) {
		ax_log(AX_LOG_ERR, "mm: no HHDM from bootloader");
		return -1;
	}
	for (size_t i = 0; i < ax_boot_memmap_count(); i++) {
		const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
		if (e->base + e->length > max_end)
			max_end = e->base + e->length;
	}
	/* The HHDM must stay below the MMIO region (layout in ax/paging.h). */
	if (bi->hhdm_offset < AX_KERNEL_BASE || bi->hhdm_offset + max_end > AX_MMIO_BASE) {
		ax_log(AX_LOG_ERR, "mm: HHDM 0x%llx + 0x%llx overlaps the kernel layout",
		       (unsigned long long)bi->hhdm_offset, (unsigned long long)max_end);
		return -2;
	}
	size_t n = ax_memmap_boot(0, 0, regions, AX_MEMMAP_MAX_COPY);
	if (n == (size_t)-1) {
		ax_log(AX_LOG_ERR, "mm: memory map too large");
		return -3;
	}
	int rc = ax_early_alloc_init(regions, n, bi->hhdm_offset);
	if (rc) {
		ax_log(AX_LOG_ERR, "mm: early_alloc_init failed (%d)", rc);
		return rc;
	}
	ax_mmio_init(bi->hhdm_offset);
	ax_log(AX_LOG_INFO, "mm: early init ok, hhdm=0x%llx usable_regions=%u max_phys=0x%llx",
	       (unsigned long long)bi->hhdm_offset, (unsigned)n, (unsigned long long)max_end);
	return 0;
}

static int fails;
#define CHECK(c, ...) do { if (c) ax_log(AX_LOG_INFO, "mm-early: PASS " __VA_ARGS__); \
	else { ax_log(AX_LOG_ERR, "mm-early: FAIL " __VA_ARGS__); fails++; } } while (0)

int ax_mm_early_selftest(void)
{
	fails = 0;

	/* LAPIC: ID and version registers. Version low byte is nonzero on a real/QEMU LAPIC. */
	volatile uint32_t *lapic = ax_mmio_map(0xFEE00000ull, 0x1000);
	CHECK(lapic != 0 && (uint64_t)(uintptr_t)lapic >= AX_MMIO_BASE, "lapic mapped in MMIO region");
	if (lapic) {
		uint32_t ver = lapic[0x30 / 4];
		ax_log(AX_LOG_INFO, "mm-early: lapic id=0x%x ver=0x%x", (unsigned)lapic[0x20 / 4], (unsigned)ver);
		CHECK((ver & 0xFF) != 0 && ver != 0xFFFFFFFFu, "lapic version register readable");
	}

	/* Idempotence, page offset, refcount. */
	void *again = ax_mmio_map(0xFEE00000ull, 0x1000);
	CHECK(again == (void *)lapic, "same range returns same VA");
	void *inner = ax_mmio_map(0xFEE00030ull, 4);
	CHECK(inner == (void *)((volatile char *)lapic + 0x30), "page offset preserved inside live mapping");
	ax_mmio_unmap(inner, 4);
	ax_mmio_unmap(again, 0x1000);
	CHECK(((volatile uint32_t *)lapic)[0x30 / 4] != 0xFFFFFFFFu, "mapping still live after 2 of 3 unmaps");

	/* IOAPIC: write IOREGSEL=1 (version), read IOWIN. */
	volatile uint32_t *io = ax_mmio_map(0xFEC00000ull, 0x20);
	CHECK(io != 0, "ioapic mapped");
	if (io) {
		io[0] = 1;
		uint32_t v = io[0x10 / 4];
		ax_log(AX_LOG_INFO, "mm-early: ioapic version reg=0x%x", (unsigned)v);
		CHECK((v & 0xFF) != 0 && v != 0xFFFFFFFFu, "ioapic version register readable");
	}

	/* HPET: general capabilities (64-bit, vendor id in bits 31:16). */
	volatile uint64_t *hpet = ax_mmio_map(0xFED00000ull, 0x1000);
	CHECK(hpet != 0, "hpet mapped");
	if (hpet) {
		uint64_t cap = hpet[0];
		ax_log(AX_LOG_INFO, "mm-early: hpet cap=0x%llx", (unsigned long long)cap);
		CHECK(cap != 0 && cap != ~0ull, "hpet capabilities readable");
	}

	/* Unmap then map again: last unmap released the mapping (new VA, still works). */
	ax_mmio_unmap((void *)lapic, 0x1000);
	volatile uint32_t *l2 = ax_mmio_map(0xFEE00000ull, 0x1000);
	CHECK(l2 != 0 && l2 != lapic, "remap after last unmap gets a fresh VA");
	if (l2)
		CHECK((l2[0x30 / 4] & 0xFF) != 0, "remapped lapic readable");
	ax_mmio_unmap((void *)l2, 0x1000);

	/* ACPI RSDP through the read-only mapper (not in the HHDM under rev 3). */
	uint64_t rsdp = ax_boot_info()->rsdp_phys;
	if (rsdp) {
		const char *sig = ax_phys_map_ro(rsdp, 20);
		CHECK(sig != 0, "rsdp mapped read-only");
		if (sig) {
			const char exp[] = "RSD PTR ";
			int ok = 1;
			for (int i = 0; i < 8; i++)
				ok &= sig[i] == exp[i];
			CHECK(ok, "rsdp signature reads \"RSD PTR \"");
			ax_phys_unmap_ro(sig, 20);
		}
	} else {
		ax_log(AX_LOG_WARN, "mm-early: no RSDP, ro-mapper check skipped");
	}

	/* Failure paths return NULL. */
	CHECK(ax_mmio_map(0xFEE00000ull, 0) == 0, "len 0 rejected");
	CHECK(ax_mmio_map(~0ull - 8, 64) == 0, "overflowing range rejected");
	CHECK(ax_mmio_map(512ull << 30, 16) == 0, "phys at 512 GiB rejected");

	ax_log(AX_LOG_INFO, "mm-early: selftest %s (%d failed)", fails ? "FAILED" : "OK", fails);
	return fails;
}
