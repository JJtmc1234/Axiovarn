/* SPDX-License-Identifier: MIT */
/* fake_memmap.h - fake Limine memory map fixtures and an oracle (L04-W09, T005).
 * Host-tested infrastructure only. Uses the real struct limine_memmap_* from ax/limine.h
 * (build with -I kernel/include), so code that takes a struct limine_memmap_response * or
 * L06's ax/boot.h accessor can be fed `&m->resp` unchanged.
 *
 * Oracle policy ("usable"): a 4 KiB page is usable iff it lies fully inside USABLE entries
 * (partial pages dropped, i.e. base rounded up and end rounded down) AND is not touched at all
 * by any entry of another type (partially covered pages round OUTWARD for non-usable entries).
 * Where entries overlap, the non-usable entry wins. Zero-length entries are ignored; an entry
 * whose end would pass 2^64 is clamped to the top of the address space (the very last page, 0xFFFFFFFFFFFFF000, is never reported usable because a segment end of 2^64 is not representable). A PMM may legitimately
 * be stricter (e.g. skip the first 1 MiB) but must never hand out a page the oracle rejects. */
#ifndef FAKE_MEMMAP_H
#define FAKE_MEMMAP_H
#include <stdint.h>
#include <stddef.h>
#include <ax/limine.h>

/* Page-aligned [base, end) run of usable memory after applying the policy; sorted, merged. */
struct fake_seg { uint64_t base, end; };

struct fake_memmap {
	struct limine_memmap_response resp;       /* resp.entries / resp.entry_count kept in sync */
	struct limine_memmap_entry **ptrs;        /* what resp.entries points at */
	struct limine_memmap_entry *store;
	size_t count, cap;
	struct fake_seg *segs;                    /* lazily rebuilt oracle cache */
	size_t nsegs;
	int dirty;
};

enum fake_memmap_fixture_id {
	FM_QEMU_TYPICAL,   /* shape of a 224 MiB q35/OVMF+Limine guest: low RAM, ROM hole, kernel, ACPI, MMIO */
	FM_TINY,           /* one 3 page usable entry + 1 reserved page */
	FM_UNALIGNED,      /* usable entries with unaligned base and/or end, one smaller than a page */
	FM_OVERLAP,        /* overlapping/duplicate usable entries and a reserved entry inside them */
	FM_256,            /* 256 entries (128 usable + 128 reserved), exact answer known: 32768 pages */
	FM_EMPTY,          /* zero entries */
	FM_UNSORTED,       /* valid non-overlapping entries in descending address order */
	FM_HIGH,           /* usable RAM above 4 GiB and one entry at 512 GiB (beyond a 64 GiB arena) */
	FM_TOPWRAP,        /* entry whose base+length overflows 2^64 */
	FM_ALL_RESERVED,   /* no usable memory at all */
	FM_ZERO_LEN,       /* zero-length entries mixed with one real usable entry */
	FM_COUNT
};

struct fake_memmap *fake_memmap_new(void);
void fake_memmap_free(struct fake_memmap *m);
/* Append an entry; returns 0 or -1 (ENOMEM). Order is preserved, nothing is validated. */
int fake_memmap_add(struct fake_memmap *m, uint64_t base, uint64_t len, uint64_t type);

struct fake_memmap *fake_memmap_fixture(enum fake_memmap_fixture_id id);
const char *fake_memmap_fixture_name(enum fake_memmap_fixture_id id);
/* Deterministic pseudo-random map of up to n entries below 4 GiB (aligned or not, overlaps
 * possible). Same seed, same map. For fuzz-style PMM tests. */
struct fake_memmap *fake_memmap_random(uint64_t seed, size_t n);

/* ---- oracle ---- */
uint64_t fake_memmap_usable_pages(const struct fake_memmap *m);
int fake_memmap_page_is_usable(const struct fake_memmap *m, uint64_t phys);   /* phys page aligned */
/* i-th usable segment (sorted, merged); 0 when i is past the end. */
int fake_memmap_usable_segment(const struct fake_memmap *m, size_t i, struct fake_seg *out);
#endif
