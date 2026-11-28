/* SPDX-License-Identifier: GPL-3.0-only */
/* Early mm bring-up and boot-time self-check. See ax/mm.h. Owner: L04-W06. */
#include <ax/mm.h>
#include <ax/boot.h>
#include <ax/memmap.h>
#include <ax/early_alloc.h>
#include <ax/mmio.h>
#include <ax/mmio_limit.h>
#include <ax/mm_cpu.h>
#include <ax/paging.h>
#include <ax/log.h>
#include <ax/limine.h>
#include <ax/walk.h>

#ifdef AX_MM_DEBUG
static uint64_t pat_handoff;

static uint64_t rd_pat(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277u));
	return ((uint64_t)hi << 32) | lo;
}
#endif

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
#ifdef AX_MM_DEBUG
	pat_handoff = rd_pat();
	ax_log(AX_LOG_INFO, "mm: IA32_PAT at handoff = 0x%llx", (unsigned long long)pat_handoff);
#endif
	/* CPU paging state first: PAT (UC/WC types), EFER.NXE, CR0.WP, CR4.PGE. */
	ax_mm_cpu_probe();
	int cpurc = ax_mm_cpu_init();
	if (cpurc)
		ax_log(AX_LOG_WARN, "mm: ax_mm_cpu_init returned %d (PAT or probe missing)", cpurc);
#ifdef AX_MM_DEBUG
	ax_log(AX_LOG_INFO, "mm: IA32_PAT after ax_mm_cpu_init = 0x%llx", (unsigned long long)rd_pat());
#endif
	ax_log(AX_LOG_INFO, "mm: cpu init rc=%d pat=%d nx=%d", cpurc, (int)ax_mm_cpu_caps()->pat, (int)ax_mm_cpu_nx());
	int rc = ax_early_alloc_init(regions, n, bi->hhdm_offset);
	if (rc) {
		ax_log(AX_LOG_ERR, "mm: early_alloc_init failed (%d)", rc);
		return rc;
	}
	ax_mmio_init(bi->hhdm_offset);
	/* max_phys: highest end of ANY memory-map entry (reserved, MMIO holes, ACPI
	 * included). It is NOT the RAM size; it is only used for the HHDM overlap check.
	 * usable_top: highest end of the usable regions, which is what the PMM sizes from. */
	uint64_t usable_top = 0;
	for (size_t i = 0; i < n; i++)
		if (regions[i].end > usable_top)
			usable_top = regions[i].end;
	ax_log(AX_LOG_INFO, "mm: early init ok, hhdm=0x%llx usable_regions=%u max_phys=0x%llx usable_top=0x%llx",
	       (unsigned long long)bi->hhdm_offset, (unsigned)n, (unsigned long long)max_end,
	       (unsigned long long)usable_top);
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
	{
		unsigned eb = ax_mmio_eff_bits(ax_mm_cpu_caps()->phys_bits);
		uint64_t lim = 1ull << eb;
		ax_log(AX_LOG_INFO, "mm-early: phys limit 1<<%u = 0x%llx", eb, (unsigned long long)lim);
		CHECK(ax_mmio_map(lim, 16) == 0, "phys at CPU width limit rejected");
		CHECK(ax_mmio_map(lim - 8, 16) == 0, "range crossing CPU width limit rejected");
		CHECK(ax_phys_map_ro(lim, 16) == 0, "ro map above CPU width rejected");
		/* Modern 64-bit BAR placement (OVMF: virtio-net BAR4 at 0x380000000000). */
		if (eb >= 46) {
			void *hi = ax_mmio_map(0x380000000000ull, 0x4000);
			CHECK(hi != 0, "high BAR 0x380000000000 maps");
			CHECK(hi && ax_mmio_map(0x380000000000ull + 0x10, 4) == (void *)((char *)hi + 0x10), "high BAR idempotent+offset");
			if (hi) {
				ax_mmio_unmap((char *)hi + 0x10, 4);
				ax_mmio_unmap(hi, 0x4000);
			}
		}
		/* Last page below the limit maps (nothing needs to be there). */
		void *top = ax_mmio_map(lim - 0x1000, 0x1000);
		CHECK(top != 0, "last page below limit maps");
		if (top)
			ax_mmio_unmap(top, 0x1000);
	}

	ax_log(AX_LOG_INFO, "mm-early: selftest %s (%d failed)", fails ? "FAILED" : "OK", fails);
	return fails;
}

#ifdef AX_MM_DEBUG
/* Read-only report: how is the Limine framebuffer mapped, and what cache type does
 * that PTE select under the default PAT vs the layout ax_mm_cpu_init programs?
 * (PAT idx = PAT<<2 | PCD<<1 | PWT.) Touches nothing. */
extern volatile struct limine_framebuffer_request limine_framebuffer_request;

static const char *pat_name(uint64_t pat, int idx)
{
	switch ((pat >> (8 * idx)) & 0xFF) {
	case 0: return "UC";
	case 1: return "WC";
	case 4: return "WT";
	case 5: return "WP";
	case 6: return "WB";
	case 7: return "UC-";
	default: return "??";
	}
}

static void *fb_p2v(uint64_t phys, void *ctx)
{
	(void)ctx;
	return (void *)(uintptr_t)(ax_boot_info()->hhdm_offset + phys);
}
static const struct ax_walk_ops fb_ops = { fb_p2v, 0, 0 };

static void fb_pte_report(uint64_t va, const char *what)
{
	struct ax_walk_result r;
	int rc = ax_walk_lookup(&fb_ops, ax_cr3_read() & AX_PTE_ADDR, va, &r);
	if (rc) {
		ax_log(AX_LOG_WARN, "mm-fb: %s va=0x%llx not mapped (%d)", what, (unsigned long long)va, rc);
		return;
	}
	int idx = ((r.flags & AX_PTE_PAT) ? 4 : 0) | ((r.flags & AX_PTE_PCD) ? 2 : 0) | ((r.flags & AX_PTE_PWT) ? 1 : 0);
	ax_log(AX_LOG_INFO, "mm-fb: %s va=0x%llx level=%d pte=0x%llx pwt=%d pcd=%d pat=%d idx=%d limine-PAT=%s current-PAT=%s",
	       what, (unsigned long long)va, r.level, (unsigned long long)r.pte,
	       !!(r.flags & AX_PTE_PWT), !!(r.flags & AX_PTE_PCD), !!(r.flags & AX_PTE_PAT), idx,
	       pat_name(pat_handoff, idx), pat_name(rd_pat(), idx));
}

void ax_mm_fb_report(void)
{
	struct limine_framebuffer_response *r = limine_framebuffer_request.response;
	if (!r || !r->framebuffer_count || !r->framebuffers[0]) {
		ax_log(AX_LOG_INFO, "mm-fb: no framebuffer");
		return;
	}
	struct limine_framebuffer *fb = r->framebuffers[0];
	uint64_t va = (uint64_t)(uintptr_t)fb->address;
	uint64_t size = fb->pitch * fb->height;
	ax_log(AX_LOG_INFO, "mm-fb: fb va=0x%llx %ux%u pitch=%u size=0x%llx", (unsigned long long)va,
	       (unsigned)fb->width, (unsigned)fb->height, (unsigned)fb->pitch, (unsigned long long)size);
	fb_pte_report(va, "first page");
	fb_pte_report((va + size - 1) & ~0xFFFull, "last page");
	/* A normal RAM page for comparison: the early pool itself. */
	uint64_t pb, pl;
	ax_early_alloc_pool(&pb, &pl);
	fb_pte_report(ax_boot_info()->hhdm_offset + pb, "ram (early pool)");
}
#else
void ax_mm_fb_report(void) {}
#endif
