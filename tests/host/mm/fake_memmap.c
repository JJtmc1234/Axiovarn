/* SPDX-License-Identifier: MIT */
#include "fake_memmap.h"
#include <stdlib.h>
#include <string.h>

typedef unsigned __int128 u128;
#define PG 4096ull

struct fake_memmap *fake_memmap_new(void)
{
	struct fake_memmap *m = calloc(1, sizeof(*m));
	if (m)
		m->resp.revision = 0;
	return m;
}

void fake_memmap_free(struct fake_memmap *m)
{
	if (!m)
		return;
	free(m->store);
	free(m->ptrs);
	free(m->segs);
	free(m);
}

int fake_memmap_add(struct fake_memmap *m, uint64_t base, uint64_t len, uint64_t type)
{
	if (m->count == m->cap) {
		size_t nc = m->cap ? m->cap * 2 : 16;
		struct limine_memmap_entry *ns = realloc(m->store, nc * sizeof(*ns));
		if (!ns)
			return -1;
		m->store = ns;
		struct limine_memmap_entry **np = realloc(m->ptrs, nc * sizeof(*np));
		if (!np)
			return -1;
		m->ptrs = np;
		m->cap = nc;
	}
	m->store[m->count] = (struct limine_memmap_entry){ base, len, type };
	m->count++;
	/* store may have moved: re-point every entry pointer (Limine hands out entry**). */
	for (size_t i = 0; i < m->count; i++)
		m->ptrs[i] = &m->store[i];
	m->resp.entries = m->ptrs;
	m->resp.entry_count = m->count;
	m->dirty = 1;
	return 0;
}

/* ---- oracle ---- */
struct iv { u128 lo, hi; };

static int cmp128(const void *a, const void *b)
{
	u128 x = *(const u128 *)a, y = *(const u128 *)b;
	return x < y ? -1 : x > y;
}

static u128 end_of(const struct limine_memmap_entry *e)
{
	u128 end = (u128)e->base + e->length;
	return end > ((u128)1 << 64) ? ((u128)1 << 64) : end;      /* clamp wrap to top */
}

static int covered(const struct iv *v, size_t n, u128 lo, u128 hi)
{
	for (size_t i = 0; i < n; i++)
		if (v[i].lo <= lo && hi <= v[i].hi)
			return 1;
	return 0;
}

static int touched(const struct iv *v, size_t n, u128 lo, u128 hi)
{
	for (size_t i = 0; i < n; i++)
		if (v[i].lo < hi && lo < v[i].hi)
			return 1;
	return 0;
}

static void rebuild(struct fake_memmap *m)
{
	free(m->segs);
	m->segs = NULL;
	m->nsegs = 0;
	m->dirty = 0;
	size_t n = m->count;
	if (!n)
		return;
	struct iv *use = calloc(n, sizeof(*use)), *blk = calloc(n, sizeof(*blk));
	u128 *pts = calloc(4 * n, sizeof(*pts));
	struct fake_seg *out = calloc(2 * n + 2, sizeof(*out));
	if (!use || !blk || !pts || !out) {
		free(use); free(blk); free(pts); free(out);
		return;
	}
	size_t nu = 0, nb = 0, np = 0;
	for (size_t i = 0; i < n; i++) {
		const struct limine_memmap_entry *e = &m->store[i];
		if (!e->length)
			continue;
		u128 lo = e->base, hi = end_of(e);
		if (e->type == LIMINE_MEMMAP_USABLE) {
			lo = (lo + PG - 1) / PG * PG;           /* inward */
			hi = hi / PG * PG;
			if (hi > ((u128)1 << 64) - PG)          /* end 2^64 is not representable in a seg */
				hi = ((u128)1 << 64) - PG;          /* so the very last page is never usable */
			if (lo < hi) { use[nu++] = (struct iv){ lo, hi }; pts[np++] = lo; pts[np++] = hi; }
		} else {
			lo = lo / PG * PG;                      /* outward */
			hi = (hi + PG - 1) / PG * PG;
			blk[nb++] = (struct iv){ lo, hi };
			pts[np++] = lo; pts[np++] = hi;
		}
	}
	qsort(pts, np, sizeof(*pts), cmp128);
	size_t ns = 0;
	for (size_t i = 0; i + 1 < np; i++) {
		u128 lo = pts[i], hi = pts[i + 1];
		if (lo == hi)
			continue;
		if (!covered(use, nu, lo, hi) || touched(blk, nb, lo, hi))
			continue;
		if (ns && out[ns - 1].end == lo)
			out[ns - 1].end = (uint64_t)hi;          /* merge; usable ends are capped below 2^64 above */
		else
			out[ns++] = (struct fake_seg){ (uint64_t)lo, (uint64_t)hi };
	}
	m->segs = out;
	m->nsegs = ns;
	free(use); free(blk); free(pts);
}

static void ensure(const struct fake_memmap *cm)
{
	struct fake_memmap *m = (struct fake_memmap *)cm;
	if (m->dirty)
		rebuild(m);
}

int fake_memmap_usable_segment(const struct fake_memmap *m, size_t i, struct fake_seg *out)
{
	ensure(m);
	if (i >= m->nsegs)
		return 0;
	*out = m->segs[i];
	return 1;
}

uint64_t fake_memmap_usable_pages(const struct fake_memmap *m)
{
	ensure(m);
	uint64_t pages = 0;
	for (size_t i = 0; i < m->nsegs; i++)
		pages += (m->segs[i].end - m->segs[i].base) / PG;
	return pages;
}

int fake_memmap_page_is_usable(const struct fake_memmap *m, uint64_t phys)
{
	ensure(m);
	if (phys & (PG - 1))
		return 0;
	for (size_t i = 0; i < m->nsegs; i++)
		if (m->segs[i].base <= phys && phys < m->segs[i].end)
			return 1;
	return 0;
}

/* ---- fixtures ---- */
#define U LIMINE_MEMMAP_USABLE
#define R LIMINE_MEMMAP_RESERVED
#define MB (1ull << 20)

static const char *const names[FM_COUNT] = {
	"qemu_typical", "tiny", "unaligned", "overlap", "256", "empty", "unsorted",
	"high", "topwrap", "all_reserved", "zero_len",
};

const char *fake_memmap_fixture_name(enum fake_memmap_fixture_id id)
{
	return id < FM_COUNT ? names[id] : "?";
}

struct fake_memmap *fake_memmap_fixture(enum fake_memmap_fixture_id id)
{
	struct fake_memmap *m = fake_memmap_new();
	if (!m)
		return NULL;
	int rc = 0;
#define ADD(b, l, t) rc |= fake_memmap_add(m, (b), (l), (t))
	switch (id) {
	case FM_QEMU_TYPICAL:
		ADD(0x0, 0x1000, R);
		ADD(0x1000, 0x9e000, U);
		ADD(0xa0000, 0x60000, R);
		ADD(0x100000, 0x6f00000, U);
		ADD(0x7000000, 1 * MB, LIMINE_MEMMAP_EXECUTABLE_AND_MODULES);
		ADD(0x7100000, 8 * MB, LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE);
		ADD(0x7900000, 0x6700000, U);
		ADD(0xe000000, 32 * MB, LIMINE_MEMMAP_ACPI_RECLAIMABLE);
		ADD(0xfec00000, 0x1000, R);
		break;
	case FM_TINY:
		ADD(0x0, 0x1000, R);
		ADD(0x10000, 3 * 0x1000, U);
		break;
	case FM_UNALIGNED:
		ADD(0x1234, 0x5000, U);            /* [0x1234,0x6234) -> pages 0x2000..0x6000 = 4 */
		ADD(0x100800, 0x1000, U);          /* spans two pages, contains none: 0 */
		ADD(0x200000, 0x1fff, U);          /* 1 page */
		ADD(0x300001, 0x1000 - 1 + 0x1000, U); /* [0x300001,0x301fff+1): 0x301000..0x302000 = 1 page */
		break;
	case FM_OVERLAP:
		ADD(0x100000, 4 * MB, U);          /* [1M,5M) */
		ADD(0x200000, 0x80000, R);         /* reserved inside: [2M,2.5M) wins */
		ADD(0x400000, 3 * MB, U);          /* overlaps first usable: [4M,7M) */
		ADD(0x100000, 4 * MB, U);          /* exact duplicate */
		break;                              /* usable = [1M,2M) + [2.5M,7M) = 256 + 1152 pages */
	case FM_256:
		for (unsigned p = 0; p < 128; p++) {
			ADD(0x100000 + p * 0x200000ull, 0x100000, U);
			ADD(0x100000 + p * 0x200000ull + 0x180000, 0x10000, R);
		}
		break;
	case FM_EMPTY:
		break;
	case FM_UNSORTED:
		ADD(0x40000000, 16 * MB, U);
		ADD(0x1000000, 0x100000, R);
		ADD(0x200000, 8 * MB, U);
		ADD(0x1000, 0x9e000, U);
		break;
	case FM_HIGH:
		ADD(0x1000, 0x9e000, U);
		ADD(0x100000, 0x3ff00000, U);
		ADD(0x100000000ull, 0x40000000, U);
		ADD(0x8000000000ull, 0x40000000, U);   /* 512 GiB: beyond any 64 GiB arena */
		break;
	case FM_TOPWRAP:
		ADD(0x100000, 0x100000, U);
		ADD(0xFFFFFFFFFFFF0000ull, 0x20000, U);   /* end wraps past 2^64 */
		break;
	case FM_ALL_RESERVED:
		ADD(0x0, 0x100000, R);
		ADD(0x100000, 0x100000, LIMINE_MEMMAP_BAD_MEMORY);
		ADD(0x200000, 0x1000, LIMINE_MEMMAP_ACPI_NVS);
		break;
	case FM_ZERO_LEN:
		ADD(0x1000, 0, U);
		ADD(0x100000, 0, R);
		ADD(0x200000, 0x10000, U);
		ADD(0x300000, 0, U);
		break;
	default:
		rc = -1;
	}
#undef ADD
	if (rc) {
		fake_memmap_free(m);
		return NULL;
	}
	return m;
}

struct fake_memmap *fake_memmap_random(uint64_t seed, size_t n)
{
	struct fake_memmap *m = fake_memmap_new();
	if (!m)
		return NULL;
	uint64_t s = seed * 0x9E3779B97F4A7C15ull + 1;
#define RND() (s ^= s << 13, s ^= s >> 7, s ^= s << 17, s)
	for (size_t i = 0; i < n; i++) {
		uint64_t base = RND() % (4096ull * MB);
		uint64_t len = RND() % (64 * MB);
		if (RND() & 1) { base &= ~0xFFFull; len &= ~0xFFFull; }
		uint64_t type = (RND() % 4) ? U : (RND() % 9);
		if (fake_memmap_add(m, base, len, type)) {
			fake_memmap_free(m);
			return NULL;
		}
	}
#undef RND
	return m;
}
