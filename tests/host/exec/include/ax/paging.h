/* SPDX-License-Identifier: MIT */
/* Host-test STAND-IN for L04's ax/paging.h: only what kernel/exec and its tests use. run.sh uses the real
 * kernel/include/ax/paging.h instead as soon as it exists in the tree. Values copied from L04's header. */
#ifndef AX_PAGING_H
#define AX_PAGING_H
#include <stddef.h>
#include <stdint.h>
struct ax_aspace;
#define AX_MAP_WRITE (1u << 0)
#define AX_MAP_USER  (1u << 1)
#define AX_MAP_EXEC  (1u << 2)
#define AX_USER_MAX  0x00007FFFFFFFF000ull
int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags);
int ax_aspace_copy_to(struct ax_aspace *as, uint64_t dst_virt, const void *src, size_t len);
int ax_aspace_copy_from(struct ax_aspace *as, void *dst, uint64_t src_virt, size_t len);
struct ax_aspace *ax_aspace_new(void);
int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags);
#endif
