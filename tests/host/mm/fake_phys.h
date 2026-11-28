/* SPDX-License-Identifier: MIT */
/* fake_phys.h - fake physical memory arena for host tests of kernel mm (L04-W09, T005).
 *
 * One big anonymous mmap region models physical addresses [0, span). Every page starts
 * PROT_NONE ("not RAM"); fake_phys_back() makes ranges accessible ("RAM"). Touching a
 * non-backed page, or running off either end of the arena, raises SIGSEGV, so a PMM that
 * hands out a reserved frame, or a walker that follows a wild table pointer, fails loudly
 * on Mother under ASan/UBSan instead of silently corrupting memory.
 *
 * Fake HHDM: virt = phys + fake_hhdm_offset(), exactly like the real kernel's
 * `phys + hhdm_offset`, so code under test can do plain pointer arithmetic. The offset is
 * the arena's real address (arena base corresponds to phys 0), computed modulo 2^64.
 * Host-tested infrastructure only, not QEMU-verified. */
#ifndef FAKE_PHYS_H
#define FAKE_PHYS_H
#include <stdint.h>
#include <stddef.h>

#define FAKE_PAGE_SIZE 4096ull

struct fake_memmap;

/* Reserve `span` bytes of address space (rounded up to a page, 4 KiB..64 GiB, NORESERVE so
 * 16 GiB costs nothing until backed). Nothing is accessible yet. 0 on success, -1 on error.
 * Calling init twice without fini is an error. */
int fake_phys_init(uint64_t span);
void fake_phys_fini(void);
uint64_t fake_phys_span(void);

/* Make [base, base+len) accessible RAM (zero filled, page aligned required) or inaccessible
 * again (contents discarded). Return 0, or -1 if misaligned or outside the span. */
int fake_phys_back(uint64_t base, uint64_t len);
int fake_phys_unback(uint64_t base, uint64_t len);
/* Back exactly the pages the oracle says are usable (see fake_memmap_page_is_usable);
 * everything else stays PROT_NONE. Clamps to the span; returns pages backed, -1 on error. */
int64_t fake_phys_back_memmap(const struct fake_memmap *m);
int fake_phys_is_backed(uint64_t phys);          /* tracked by us, no SIGSEGV */

/* The fake HHDM. fake_p2v/fake_v2p return NULL / (uint64_t)-1 if outside the span. They do
 * NOT check backing: dereferencing an unbacked page faults, which is the point. */
uint64_t fake_hhdm_offset(void);
void *fake_p2v(uint64_t phys);
uint64_t fake_v2p(const void *virt);

/* Convenience for tests (touch only backed pages). */
void fake_phys_fill(uint64_t base, uint64_t len, uint8_t byte);
int fake_phys_all_equal(uint64_t base, uint64_t len, uint8_t byte);   /* 1 if every byte == byte */
#endif
