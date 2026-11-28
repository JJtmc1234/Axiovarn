/* SPDX-License-Identifier: GPL-3.0-only */
/* Kernel stacks with an unmapped guard page (T005, L04-W08).
 *
 * Each stack is `pages` usable pages with one unmapped guard page directly
 * below, carved from a dedicated arena in the kernel half. Frames are mapped
 * with ax_map_alloc (the mapping owns them) in the kernel space; the kernel
 * half is shared by every address space, so a stack is usable after any
 * ax_aspace_switch. Overflow hits the guard page and faults.
 *
 * Arena VA is handed out by a bump pointer. Freed ranges go on a small
 * extent list and are reused first-fit for the same size or smaller; there
 * is no coalescing (v1). Not IRQ-safe beyond a cli guard; SMP needs a lock. */
#include <stddef.h>
#include <stdint.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/log.h>

/* T042 follow-up (L04-W03): the first stack must not sit at a known address. On the first allocation the bump
 * pointer is moved to a random page-aligned offset inside the lower half of the arena (2^23 pages = 23 bits for
 * the 64 GiB arena). If the RNG is not seeded yet the offset stays 0 and ONE log line says so (it never prints the
 * offset or any address). Pinned to 0 (no RNG reference at all) for host tests, AX_KSTACK_TEST_SIZE builds and
 * with -DAX_KSTACK_NO_RAND=1 (the control build of tests/qemu/kstack-rand.sh).
 * OPEN ITEM (L06/L16): the mm_kstack_guard selftest runs inside arch_init, before random_boot_init, so it always runs at
 * offset 0; a randomised-base run of it needs that suite moved after random_boot_init. */
#if !defined(AX_KSTACK_RAND)
#if defined(AX_HOST_TEST) || defined(AX_KSTACK_TEST_SIZE) || defined(AX_KSTACK_NO_RAND)
#define AX_KSTACK_RAND 0
#else
#define AX_KSTACK_RAND 1
#endif
#endif
#if AX_KSTACK_RAND
#include <ax/random.h>
#endif

/* Arena VA and size come from ax/paging.h (AX_KSTACK_BASE/SIZE, recorded by
 * W06 with static asserts against the MMIO region and kernel image). */
#define KSTACK_ARENA_BASE AX_KSTACK_BASE
#ifdef AX_KSTACK_TEST_SIZE            /* host tests: tiny arena to reach exhaustion */
#define KSTACK_ARENA_SIZE AX_KSTACK_TEST_SIZE
#else
#define KSTACK_ARENA_SIZE AX_KSTACK_SIZE
#endif
#define KSTACK_MAX_PAGES  64u                    /* 256 KiB per stack */
#define KSTACK_FREE_SLOTS 256

struct extent { uint64_t base; size_t npages; };   /* includes the guard page */

static uint64_t bump = KSTACK_ARENA_BASE;
static struct extent freelist[KSTACK_FREE_SLOTS];

#ifdef AX_HOST_TEST   /* host unit tests: no privileged instructions */
static uint64_t irq_save(void) { return 0; }
static void irq_restore(uint64_t f) { (void)f; }
#else
static uint64_t irq_save(void)
{
	uint64_t f;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(f) :: "memory");
	return f;
}

static void irq_restore(uint64_t f)
{
	if (f & (1u << 9))
		__asm__ volatile("sti" ::: "memory");
}
#endif

static int start_done;

/* Once, before the first VA is handed out: random start offset (see top of file). */
static void rand_start_once(void)
{
#if AX_KSTACK_RAND
	uint64_t f, r = 0;
	int rc = 0, did = 0;

	if (start_done)
		return;
	f = irq_save();
	if (!start_done) {
		start_done = 1;
		did = 1;
		if (bump == KSTACK_ARENA_BASE) {          /* nothing handed out yet */
			rc = rng_get_bytes(&r, sizeof r);
			if (rc == 0)
				bump += (r % ((KSTACK_ARENA_SIZE / 2) / AX_PAGE_SIZE)) * AX_PAGE_SIZE;
		}
	}
	irq_restore(f);
	r = 0;
	__asm__ volatile("" : : "r"(r) : "memory");     /* do not let the wipe be optimised away */
	if (did && rc != 0)
		ax_log(AX_LOG_WARN, "kstack: RNG not seeded, stack arena start not randomised");
#endif
}

/* Take VA for guard + pages; returns the guard page address or 0. */
static uint64_t va_take(size_t total)
{
	for (int i = 0; i < KSTACK_FREE_SLOTS; i++) {
		if (freelist[i].npages >= total) {   /* first fit, split the remainder */
			uint64_t b = freelist[i].base;
			freelist[i].base += total * AX_PAGE_SIZE;
			freelist[i].npages -= total;
			return b;
		}
	}
	if (bump + total * AX_PAGE_SIZE > KSTACK_ARENA_BASE + KSTACK_ARENA_SIZE)
		return 0;
	uint64_t b = bump;
	bump += total * AX_PAGE_SIZE;
	return b;
}

static void va_give(uint64_t base, size_t total)
{
	uint64_t end = base + total * AX_PAGE_SIZE;

	/* Merge with neighbouring free extents. */
	for (int i = 0; i < KSTACK_FREE_SLOTS; i++) {
		if (freelist[i].npages == 0)
			continue;
		uint64_t eb = freelist[i].base;
		uint64_t ee = eb + freelist[i].npages * AX_PAGE_SIZE;
		if (ee == base) {            /* extent just below us */
			base = eb;
			freelist[i].npages = 0;
		} else if (eb == end) {      /* extent just above us */
			end = ee;
			freelist[i].npages = 0;
		}
	}
	total = (size_t)((end - base) / AX_PAGE_SIZE);

	if (end == bump) {               /* top of the used arena: give it back to the bump pointer */
		bump = base;
		return;
	}
	for (int i = 0; i < KSTACK_FREE_SLOTS; i++) {
		if (freelist[i].npages == 0) {
			freelist[i].base = base;
			freelist[i].npages = total;
			return;
		}
	}
	/* List full: the VA is leaked, never reused. Arena is 64 GiB, so this is
	 * harmless in v1. */
}

void *ax_kstack_alloc(size_t pages)
{
	if (pages == 0 || pages > KSTACK_MAX_PAGES)
		return NULL;
	size_t total = pages + 1;

	rand_start_once();
	uint64_t f = irq_save();
	uint64_t guard = va_take(total);
	irq_restore(f);
	if (!guard)
		return NULL;

	uint64_t low = guard + AX_PAGE_SIZE;   /* guard page stays unmapped */
	if (ax_map_alloc(ax_aspace_kernel(), low, pages * AX_PAGE_SIZE, AX_MAP_WRITE) != 0) {
		f = irq_save();
		va_give(guard, total);
		irq_restore(f);
		return NULL;
	}
	return (void *)(uintptr_t)low;
}

void ax_kstack_free(void *stack, size_t pages)
{
	if (!stack || pages == 0 || pages > KSTACK_MAX_PAGES)
		return;
	uint64_t low = (uint64_t)(uintptr_t)stack;
	if (low < KSTACK_ARENA_BASE + AX_PAGE_SIZE ||
	    low >= KSTACK_ARENA_BASE + KSTACK_ARENA_SIZE || (low & (AX_PAGE_SIZE - 1)))
		return;
	ax_unmap(ax_aspace_kernel(), low, pages * AX_PAGE_SIZE);   /* frees owned frames */

	uint64_t f = irq_save();
	va_give(low - AX_PAGE_SIZE, pages + 1);
	irq_restore(f);
}
