/* SPDX-License-Identifier: GPL-3.0-only */
/* Cross address-space copies (T005, L04-W08).
 * Translate each page through the target space's walker (ax_translate) and
 * access the frame through its HHDM alias, so the copy works on read-only and
 * NX pages and on spaces that are not current. Allocates nothing, maps
 * nothing. Returns -EFAULT if a page in the range is unmapped; partial
 * progress is not rolled back. The kernel has no libc, so loops are local. */
#include <stddef.h>
#include <stdint.h>
#include <ax/pmm.h>
#include <ax/paging.h>

#ifndef EFAULT
#define EFAULT 14
#endif
#ifndef EINVAL
#define EINVAL 22
#endif

#define PG_MASK (AX_PAGE_SIZE - 1)

static void bcopy_fwd(uint8_t *d, const uint8_t *s, size_t n)
{
	while (n--)
		*d++ = *s++;
}

static void bzero_k(uint8_t *d, size_t n)
{
	while (n--)
		*d++ = 0;
}

/* Frame byte pointer for virt in as, or NULL if unmapped. */
static uint8_t *frame_ptr(struct ax_aspace *as, uint64_t virt)
{
	uint64_t phys;
	if (ax_translate(as, virt & ~PG_MASK, &phys, NULL) != 0)
		return NULL;
	return (uint8_t *)ax_phys_to_virt((phys & ~PG_MASK) | (virt & PG_MASK));
}

/* Bytes left in the page containing virt, capped at remaining. */
static size_t chunk(uint64_t virt, size_t remaining)
{
	size_t room = AX_PAGE_SIZE - (size_t)(virt & PG_MASK);
	return remaining < room ? remaining : room;
}

static int range_ok(uint64_t virt, size_t len)
{
	return virt + len >= virt;   /* no wraparound */
}

int ax_aspace_copy_to(struct ax_aspace *as, uint64_t dst_virt, const void *src, size_t len)
{
	const uint8_t *s = src;
	if (!as || !range_ok(dst_virt, len))
		return -EINVAL;
	while (len) {
		size_t n = chunk(dst_virt, len);
		uint8_t *d = frame_ptr(as, dst_virt);
		if (!d)
			return -EFAULT;
		bcopy_fwd(d, s, n);
		dst_virt += n; s += n; len -= n;
	}
	return 0;
}

int ax_aspace_copy_from(struct ax_aspace *as, void *dst, uint64_t src_virt, size_t len)
{
	uint8_t *d = dst;
	if (!as || !range_ok(src_virt, len))
		return -EINVAL;
	while (len) {
		size_t n = chunk(src_virt, len);
		const uint8_t *s = frame_ptr(as, src_virt);
		if (!s)
			return -EFAULT;
		bcopy_fwd(d, s, n);
		src_virt += n; d += n; len -= n;
	}
	return 0;
}

int ax_aspace_zero(struct ax_aspace *as, uint64_t dst_virt, size_t len)
{
	if (!as || !range_ok(dst_virt, len))
		return -EINVAL;
	while (len) {
		size_t n = chunk(dst_virt, len);
		uint8_t *d = frame_ptr(as, dst_virt);
		if (!d)
			return -EFAULT;
		bzero_k(d, n);
		dst_virt += n; len -= n;
	}
	return 0;
}
