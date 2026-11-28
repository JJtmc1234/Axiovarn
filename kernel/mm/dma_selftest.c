/* SPDX-License-Identifier: GPL-3.0-only */
/* In-kernel DMA allocator selftest for QEMU (T023, L11-W10).
 *
 * STATUS: UNRUN. Written against the frozen T023 API (agents/L11/T023-PLAN.md) and L04's
 * T005 mm API (branch agent/L04-W06-mm). Neither is on main yet, so this has not been
 * compiled into a kernel nor run in QEMU. Whole file is compiled out unless
 * -DAX_DMA_SELFTEST, so it cannot break a normal build.
 *
 * Enable without touching main.c (same trick as kernel/sched/sched_selftest.c):
 *   tests/qemu/dma.sh   builds with CFLAGS=-DAX_DMA_SELFTEST LDFLAGS=--wrap=kmain
 * Output uses the AXV-TEST marker format (docs/DECISIONS.md). Exit via isa-debug-exit
 * (0x10 pass -> QEMU 33, 0x11 fail -> QEMU 35).
 *
 * The wrapped kmain replaces the real one, so it must do the mm bring-up itself, in the
 * order documented in ax/mm.h: ax_mm_early_init, ax_pmm_init, ax_paging_init. Build with
 * -DAX_DMA_SELFTEST_NO_BRINGUP if the real boot path already does this before our hook.
 */
#if defined(AX_DMA_SELFTEST) && AX_DMA_SELFTEST

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/debug_exit.h>
#include <ax/dma.h>
#include <ax/barrier.h>
#include <ax/delay.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/mm.h>
#include <ax/memmap.h>
#include <ax/early_alloc.h>
#include <ax/dma_selftest.h>
#include "dma_stats.h"   /* W02, not frozen API: selftest only */

#define SUITE "dma"
#define TSUITE "dma-timing"
#define PAGE 4096u

static int npass, nfail, nskip;   /* nskip stays 0: no case is skipped */
static const char *cur = SUITE;
static void result(const char *name, bool ok)
{
	printk("AXV-TEST %s %s.%s\n", ok ? "PASS" : "FAIL", cur, name);
	if (ok) npass++; else nfail++;
}
static bool all_zero(const volatile unsigned char *p, size_t n)
{
	for (size_t i = 0; i < n; i++) if (p[i]) return false;
	return true;
}
static void fill(volatile unsigned char *p, size_t n, unsigned char v)
{
	for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(v + i);
}

/* Every page of [virt, virt+size) must translate to phys + i*PAGE (physical contiguity). */
static bool contiguous(void *virt, size_t size, uint64_t phys)
{
	for (size_t off = 0; off < size; off += PAGE)
		if (ax_virt_to_phys((char *)virt + off) != phys + off) return false;
	return true;
}

static bool cond_true(void *arg) { (void)arg; return true; }
static bool cond_false(void *arg) { (void)arg; return false; }
static bool cond_after(void *arg) { return ax_clock_us() >= *(uint64_t *)arg; }

static void test_virtio_case(void)
{
	/* The exact call L07-W03 virtio-blk needs: ~70 KiB, align 4096, zeroed, contiguous. */
	const size_t sz = 70 * 1024;
	uint64_t phys = 0;
	void *v = ax_dma_alloc(sz, 4096, &phys);
	result("70k.nonnull", v != NULL);
	if (!v) return;
	result("70k.phys-aligned", phys != 0 && (phys & 4095) == 0);
	result("70k.zeroed", all_zero(v, sz));
	result("70k.virt-matches-phys", ax_virt_to_phys(v) == phys && ax_phys_to_virt_dma(phys) == v);
	result("70k.contiguous", contiguous(v, sz, phys));
	result("70k.bus-is-phys", ax_phys_to_bus(phys) == phys);
	fill(v, sz, 0x5a);
	ax_dma_free(v, sz);

	/* Dirty memory must come back zeroed. Tries a few times: the PMM may hand out another block. */
	bool zero_after_dirty = true;
	for (int i = 0; i < 4; i++) {
		uint64_t p2;
		void *w = ax_dma_alloc(sz, 4096, &p2);
		if (!w) { zero_after_dirty = false; break; }
		if (!all_zero(w, sz)) zero_after_dirty = false;
		fill(w, sz, 0xa5);
		ax_dma_free(w, sz);
	}
	result("70k.rezeroed-after-reuse", zero_after_dirty);
}

static void test_alignment(void)
{
	static const size_t aligns[] = { 0, 1, 16, 64, 512, 4096 };
	bool ok = true;
	for (unsigned i = 0; i < sizeof aligns / sizeof aligns[0]; i++) {
		uint64_t phys = 0;
		void *v = ax_dma_alloc(100, aligns[i], &phys);
		size_t a = aligns[i] ? aligns[i] : 1;
		if (!v || (phys & (a - 1)) || ax_virt_to_phys(v) != phys || !all_zero(v, 100)) ok = false;
		ax_dma_free(v, 100);
	}
	result("align.1-to-4096", ok);
}

static void test_bad_args(void)
{
	uint64_t phys = 0xdead;
	result("badarg.size0", ax_dma_alloc(0, 16, &phys) == NULL);
	result("badarg.align-not-pow2", ax_dma_alloc(64, 3, &phys) == NULL);
	result("badarg.align-8192", ax_dma_alloc(64, 8192, &phys) == NULL);
	ax_dma_free(NULL, 64);   /* must be a no-op */
	result("free.null-safe", true);
}

static void test_dma32(void)
{
	uint64_t phys = 0;
	const size_t sz = 70 * 1024;
	void *v = ax_dma_alloc_flags(sz, 4096, AX_DMA_32BIT, &phys);
	result("dma32.nonnull", v != NULL);
	if (!v) return;
	result("dma32.below-4g", phys + sz <= (1ull << 32));
	result("dma32.zeroed", all_zero(v, sz));
	ax_dma_free(v, sz);
}

static void test_free_misuse(void)
{
	/* Double free and wrong-pointer free must be rejected and counted by the DMA table,
	 * without reaching the PMM and without damaging the allocator. */
	uint64_t pbad0 = ax_pmm_bad_frees(), dbad0 = ax_dma_bad_frees();
	struct ax_dma_stats st0, st1;
	ax_dma_get_stats(&st0);
	uint64_t phys;
	void *v = ax_dma_alloc(8192, 4096, &phys);
	ax_dma_free(v, 8192);
	ax_dma_free(v, 8192);                              /* double free */
	ax_dma_free((char *)v + 16, 8192);                 /* not a block start */
	uint64_t p2;
	void *w = ax_dma_alloc(8192, 4096, &p2);
	bool alive = w && all_zero(w, 8192) && contiguous(w, 8192, p2);
	result("free.misuse-survives", alive);
	result("free.misuse-counted", ax_dma_bad_frees() == dbad0 + 2);
	result("free.misuse-not-forwarded-to-pmm", ax_pmm_bad_frees() == pbad0);
	ax_dma_free(w, 8192);
	ax_dma_get_stats(&st1);
	result("stats.live-balanced", st1.live == st0.live && st1.allocs - st0.allocs == 2 && st1.frees - st0.frees == 2);
}

#define MANY 32
static void test_cycle(void)
{
	static void *ptr[MANY]; static uint64_t ph[MANY];
	const size_t sz = 1u << 20;
	int got = 0; bool ok = true;
	for (int i = 0; i < MANY; i++) {
		ptr[i] = ax_dma_alloc(sz, 4096, &ph[i]);
		if (!ptr[i]) break;
		got++;
	}
	/* No two live blocks may overlap. */
	for (int i = 0; i < got; i++)
		for (int j = i + 1; j < got; j++)
			if (ph[i] < ph[j] + sz && ph[j] < ph[i] + sz) ok = false;
	result("cycle.got-32-mib", got == MANY);
	result("cycle.no-overlap", ok);
	for (int i = 0; i < got; i++) ax_dma_free(ptr[i], sz);
	uint64_t p; void *again = ax_dma_alloc(sz, 4096, &p);
	result("cycle.reusable-after-free", again != NULL);
	ax_dma_free(again, sz);
}

static void test_barrier(void)
{
	ax_barrier(); ax_mb(); ax_rmb(); ax_wmb();
	result("barrier.callable", true);
}

static void test_timing(void)
{
	uint64_t t0 = ax_clock_us();
	uint64_t t1 = ax_clock_us();
	result("clock.monotonic", t1 >= t0);

	/* Elapsed time per the clock itself. This does not prove the clock is calibrated against
	 * real time: for that see the printed host-vs-guest note in tests/qemu/dma.sh. */
	t0 = ax_clock_us(); ax_udelay(2000); t1 = ax_clock_us();
	result("udelay.at-least-requested", t1 - t0 >= 2000);
	result("udelay.not-wildly-long", t1 - t0 < 200000);
	t0 = ax_clock_us(); ax_mdelay(5); t1 = ax_clock_us();
	result("mdelay.at-least-requested", t1 - t0 >= 5000);

	result("wait.true-immediately", ax_poll_until_us(cond_true, NULL, 1000));
	t0 = ax_clock_us();
	bool r = ax_poll_until_us(cond_false, NULL, 3000);
	t1 = ax_clock_us();
	result("wait.timeout-returns-false", !r && t1 - t0 >= 3000 && t1 - t0 < 200000);
	uint64_t deadline = ax_clock_us() + 1500;
	result("wait.cond-met-before-timeout", ax_poll_until_us(cond_after, &deadline, 100000));
}

#ifndef AX_DMA_SELFTEST_NO_BRINGUP
static bool mm_bringup(void)
{
	static struct ax_region regions[64];
	if (ax_mm_early_init() != 0) return false;
	size_t n = ax_memmap_boot(0, 0, regions, 64);   /* Limine already types the kernel image as KERNEL_AND_MODULES */
	if (n == (size_t)-1 || n == 0) return false;
	uint64_t pb, pl; ax_early_alloc_pool(&pb, &pl);
	struct ax_pmm_range res = { pb, pl };
	if (ax_pmm_init(regions, n, ax_boot_info()->hhdm_offset, &res, 1, 0) != AX_PMM_OK) return false;
	return ax_paging_init(ax_boot_info()->hhdm_offset) == 0;
}
#endif

static void begin(const char *suite) { cur = suite; npass = nfail = nskip = 0; printk("AXV-TEST BEGIN %s\n", suite); }
static int end(const char *suite)
{
	printk("AXV-TEST END %s pass=%d fail=%d skip=%d\n", suite, npass, nfail, nskip);
	return nfail;
}

/* Memory part. Call after ax_pmm_init and ax_paging_init (on agent/L04-combo: right after ax_mm_selftest).
 * Needs no clock, timer or interrupts. Returns the number of failed cases. */
int dma_selftest_mm(void)
{
	begin(SUITE);
	test_virtio_case();
	test_alignment();
	test_bad_args();
	test_dma32();
	test_free_misuse();
	test_cycle();
	test_barrier();
	return end(SUITE);
}

/* Timing part. Call after ax_clock_init (agent/L04-combo order: ... ax_irq_init, ax_clock_init, ax_timer_init, ax_sti). */
int dma_selftest_timing(void)
{
	begin(TSUITE);
	test_timing();
	return end(TSUITE);
}

#ifndef AX_DMA_SELFTEST_NO_BRINGUP
#define BRINGUP_ENABLED 1
#endif

/* Standalone path used by tests/qemu/dma.sh (kmain wrapped). Runs the mm part only: the timing part
 * needs ax_clock_init, which this path does not call; it runs from arch_init once L04 adds the call. */
void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (dma selftest build)\n");
#ifdef BRINGUP_ENABLED
	if (!mm_bringup()) {
		printk("AXV-TEST BEGIN " SUITE "\n");
		printk("AXV-TEST FAIL " SUITE ".mm-bringup\n");
		printk("AXV-TEST END " SUITE " pass=0 fail=1 skip=0\n");
		ax_debug_exit(AX_EXIT_FAIL);
	}
#endif
	ax_debug_exit(dma_selftest_mm() ? AX_EXIT_FAIL : AX_EXIT_PASS);
}

#endif /* AX_DMA_SELFTEST */
