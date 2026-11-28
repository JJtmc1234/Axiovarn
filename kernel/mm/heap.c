/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn kernel heap (T005, L04-W07).
 *
 * Small requests: slab pages, one size class per 4 KiB page, free lists per class.
 * Large requests (more than the biggest class): whole 2^order page blocks from ax_page_alloc.
 * Every block has a header and a trailing red zone. Corruption and double frees are
 * reported through heap_bug() (ax_panic in the kernel).
 *
 * v1: not callable from interrupt context, interrupts are disabled around each operation
 * (same-CPU safety only), no SMP lock yet, slab pages are never returned to the PMM.
 *
 * memcpy/memset come from ax/string.h (kernel/lib/string.c). */
#include <ax/alloc.h>  /* ax_alloc / ax_free stub contract (L07), bound to this heap below */
#include <ax/heap.h>
#include <ax/pmm.h>    /* ax_page_alloc / ax_page_free (W04), ax_phys_to_virt / ax_hhdm_virt_to_phys */
#include <ax/string.h> /* memcpy / memset (L06) */

#ifndef AX_HOST_TEST
#include <ax/log.h>
#endif

#define PAGE AX_PMM_PAGE_SIZE
#define HDR  16u                 /* per object/block header: state word + requested size */
#define RZ   8u                  /* trailing red zone */
#define LARGE_HDR 32u

#define SLAB_MAGIC   0x534c414253544f4bull /* page header */
#define LARGE_MAGIC  0x4c4152474542424cull
#define LARGE_FREED  0x4c41524745465245ull
#define ST_ALLOC     0xa110ca7ed0b1ec7ull
#define ST_FREE      0xf4eeda7a0f4ee00ull
#define RZ_BYTE      0xab
#define POISON_BYTE  0xde

int ax_heap_poison = 1;

/* slot sizes include HDR and RZ */
static const uint16_t slots[] = { 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048 };
#define NCLASS (sizeof(slots) / sizeof(slots[0]))
#define MAX_SMALL (2048u - HDR - RZ)
#define SLAB_PHDR 16u

struct slab_page { uint64_t magic; uint32_t cls; uint32_t pad; };
struct slot { uint64_t state; uint64_t size; /* user data follows */ };
struct freeobj { struct slot s; struct freeobj *next; };

static struct freeobj *freelist[NCLASS];
static struct ax_heap_stats st;

#ifdef AX_HOST_TEST
extern void ax_heap_host_bug(const char *msg, const void *p);
static inline unsigned long irq_save(void) { return 0; }
static inline void irq_restore(unsigned long f) { (void)f; }
static void heap_bug(const char *msg, const void *p) { st.bugs++; ax_heap_host_bug(msg, p); }
#else
static inline unsigned long irq_save(void)
{
	unsigned long f;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(f) : : "memory");
	return f;
}
static inline void irq_restore(unsigned long f)
{
	__asm__ volatile("pushq %0; popfq" : : "r"(f) : "memory", "cc");
}
static void heap_bug(const char *msg, const void *p) { ax_panic("heap: %s (%p)", msg, p); }
#endif

static void fill(void *p, int c, size_t n) { memset(p, c, n); }

static int class_for(size_t size)
{
	for (unsigned i = 0; i < NCLASS; i++)
		if (size <= (size_t)slots[i] - HDR - RZ)
			return (int)i;
	return -1;
}

static int rz_ok(const uint8_t *rz)
{
	for (unsigned i = 0; i < RZ; i++)
		if (rz[i] != RZ_BYTE)
			return 0;
	return 1;
}

static int refill(unsigned cls)
{
	uint64_t phys = ax_page_alloc(0, 0);
	if (!phys)
		return -1;
	uint8_t *page = ax_phys_to_virt(phys);
	struct slab_page *sp = (struct slab_page *)page;
	sp->magic = SLAB_MAGIC;
	sp->cls = cls;
	sp->pad = 0;
	st.pages_from_pmm++;
	unsigned n = (PAGE - SLAB_PHDR) / slots[cls];
	/* push in reverse so the lowest address is handed out first */
	for (unsigned i = n; i-- > 0;) {
		struct freeobj *o = (struct freeobj *)(page + SLAB_PHDR + (size_t)i * slots[cls]);
		o->s.state = ST_FREE;
		o->s.size = 0;
		if (ax_heap_poison)
			fill((uint8_t *)o + sizeof(*o), POISON_BYTE, slots[cls] - sizeof(*o));
		o->next = freelist[cls];
		freelist[cls] = o;
	}
	return 0;
}

static void *small_alloc(size_t size, unsigned cls)
{
	if (!freelist[cls] && refill(cls) < 0)
		return NULL;
	struct freeobj *o = freelist[cls];
	if (o->s.state != ST_FREE) {
		heap_bug("free list entry corrupted", o);
		return NULL;
	}
	if (ax_heap_poison) {
		const uint8_t *d = (const uint8_t *)o + sizeof(*o);
		for (size_t i = 0; i < slots[cls] - sizeof(*o); i++)
			if (d[i] != POISON_BYTE) {
				heap_bug("write after free", o);
				freelist[cls] = o->next; /* quarantine this slot */
				return NULL;
			}
	}
	freelist[cls] = o->next;
	o->s.state = ST_ALLOC;
	o->s.size = size;
	uint8_t *user = (uint8_t *)o + HDR;
	fill(user + size, RZ_BYTE, RZ);
	return user;
}

static void *large_alloc(size_t size, size_t align)
{
	size_t off = LARGE_HDR > align ? LARGE_HDR : align;
	if (size > ((size_t)1 << 40))
		return NULL;
	size_t total = off + size + RZ;
	unsigned order = 0;
	while (((size_t)PAGE << order) < total) {
		if (++order > AX_PMM_ORDER_MAX)
			return NULL;
	}
	uint64_t phys = ax_page_alloc(order, 0);
	if (!phys)
		return NULL;
	st.pages_from_pmm += 1u << order;
	uint64_t *h = ax_phys_to_virt(phys);
	h[0] = LARGE_MAGIC;
	h[1] = size;
	h[2] = order;
	h[3] = off;
	uint8_t *user = (uint8_t *)h + off;
	/* the header lives at the block start; ax_kfree finds it by page-aligning user,
	 * which is why off < PAGE_SIZE */
	fill(user + size, RZ_BYTE, RZ);
	return user;
}

static void *alloc_locked(size_t size, size_t align)
{
	if (size == 0 || align < 16 || (align & (align - 1)))
		return NULL;
	if (align == 16) {
		int c = class_for(size);
		void *p = c >= 0 ? small_alloc(size, (unsigned)c) : large_alloc(size, 16);
		if (p) {
			st.allocs++;
			st.bytes_in_use += size;
		}
		return p;
	}
	if (align > 2048)
		return NULL;
	void *p = large_alloc(size, align);
	if (p) {
		st.allocs++;
		st.bytes_in_use += size;
	}
	return p;
}

void *ax_kmalloc_aligned(size_t size, size_t align)
{
	unsigned long f = irq_save();
	void *p = alloc_locked(size, align);
	irq_restore(f);
	return p;
}

void *ax_kmalloc(size_t size) { return ax_kmalloc_aligned(size, 16); }

void *ax_kzalloc(size_t size)
{
	void *p = ax_kmalloc(size);
	if (p)
		fill(p, 0, size);
	return p;
}

/* Returns the user size, or (size_t)-1 if p is not a live heap block (heap_bug already called). */
static size_t block_size(const void *p, int *is_large, uint64_t **lh, struct slot **sl, unsigned *cls)
{
	uintptr_t page = (uintptr_t)p & ~(uintptr_t)(PAGE - 1);
	uint64_t magic = *(const uint64_t *)page;
	if (magic == SLAB_MAGIC) {
		struct slab_page *sp = (struct slab_page *)page;
		if (sp->cls >= NCLASS) {
			heap_bug("bad slab page header", p);
			return (size_t)-1;
		}
		uintptr_t rel = (uintptr_t)p - HDR - page - SLAB_PHDR;
		if ((uintptr_t)p < page + SLAB_PHDR + HDR || rel % slots[sp->cls] != 0 ||
		    rel / slots[sp->cls] >= (PAGE - SLAB_PHDR) / slots[sp->cls]) {
			heap_bug("free of pointer not at an object start", p);
			return (size_t)-1;
		}
		struct slot *s = (struct slot *)((uintptr_t)p - HDR);
		if (s->state == ST_FREE) {
			heap_bug("double free", p);
			return (size_t)-1;
		}
		if (s->state != ST_ALLOC) {
			heap_bug("bad object header (corruption or invalid free)", p);
			return (size_t)-1;
		}
		*is_large = 0;
		*sl = s;
		*cls = sp->cls;
		return (size_t)s->size;
	}
	if (magic == LARGE_MAGIC) {
		uint64_t *h = (uint64_t *)page;
		if ((uintptr_t)p != page + h[3]) {
			heap_bug("free of pointer not at a block start", p);
			return (size_t)-1;
		}
		*is_large = 1;
		*lh = h;
		return (size_t)h[1];
	}
	if (magic == LARGE_FREED)
		heap_bug("double free (large)", p);
	else
		heap_bug("free of pointer not from the heap", p);
	return (size_t)-1;
}

static void free_locked(void *p)
{
	int large;
	uint64_t *lh = NULL;
	struct slot *s = NULL;
	unsigned cls = 0;
	size_t size = block_size(p, &large, &lh, &s, &cls);
	if (size == (size_t)-1)
		return;
	if (!rz_ok((const uint8_t *)p + size)) {
		heap_bug("red zone overwritten (buffer overflow)", p);
		return; /* leave the block alone; it is damaged */
	}
	st.frees++;
	st.bytes_in_use -= size;
	if (large) {
		unsigned order = (unsigned)lh[2];
		lh[0] = LARGE_FREED;
		st.pages_from_pmm -= 1u << order;
		ax_page_free(ax_hhdm_virt_to_phys(lh), order);
		return;
	}
	struct freeobj *o = (struct freeobj *)s;
	o->s.state = ST_FREE;
	o->s.size = 0;
	if (ax_heap_poison)
		fill((uint8_t *)o + sizeof(*o), POISON_BYTE, slots[cls] - sizeof(*o));
	o->next = freelist[cls];
	freelist[cls] = o;
}

void ax_kfree(void *p)
{
	if (!p)
		return;
	unsigned long f = irq_save();
	free_locked(p);
	irq_restore(f);
}

size_t ax_ksize(const void *p)
{
	if (!p)
		return 0;
	unsigned long f = irq_save();
	int large;
	uint64_t *lh = NULL;
	struct slot *s = NULL;
	unsigned cls = 0;
	size_t n = block_size(p, &large, &lh, &s, &cls);
	size_t r = 0;
	if (n != (size_t)-1)
		r = large ? ((size_t)PAGE << lh[2]) - lh[3] - RZ : (size_t)slots[cls] - HDR - RZ;
	irq_restore(f);
	return r;
}

void *ax_krealloc(void *p, size_t size)
{
	if (!p)
		return ax_kmalloc(size);
	if (size == 0) {
		ax_kfree(p);
		return NULL;
	}
	unsigned long f = irq_save();
	int large;
	uint64_t *lh = NULL;
	struct slot *s = NULL;
	unsigned cls = 0;
	size_t old = block_size(p, &large, &lh, &s, &cls);
	void *np = NULL;
	if (old != (size_t)-1) {
		np = alloc_locked(size, 16);
		if (np) {
			memcpy(np, p, old < size ? old : size);
			free_locked(p);
		}
	}
	irq_restore(f);
	return np;
}

void ax_heap_stats(struct ax_heap_stats *out)
{
	unsigned long f = irq_save();
	*out = st;
	irq_restore(f);
}

/* ax/alloc.h stub contract (L07): zeroed memory, NULL-safe free. Filesystems bind to the real heap. */
void *ax_alloc(size_t n) { return ax_kzalloc(n); }
void ax_free(void *p) { ax_kfree(p); }
