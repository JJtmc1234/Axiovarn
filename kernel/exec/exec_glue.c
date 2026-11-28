/* SPDX-License-Identifier: GPL-3.0-only */
/* Glue between the loader's ops interface and L04's address space API (ax/paging.h, DRAFT).
 * Kept separate so exec.c/elf.c stay host-testable with a fake address space. Owner: L05-W13. */
/* Compiled only with -DAX_EXEC_ENABLE: needs ax_alloc/ax_page and the paging API linked in (T005). Until then
 * the kernel on main must still link, so this unit is empty by default. */
#ifdef AX_EXEC_ENABLE
#include "ax/exec.h"
#include "ax/paging.h"
#include <stdint.h>
#include <stddef.h>

static int glue_map(void *as, uint64_t va, uint64_t len, uint32_t prot)
{
    uint32_t f = AX_MAP_USER;
    if (prot & AX_PF_W) f |= AX_MAP_WRITE;
    if (prot & AX_PF_X) f |= AX_MAP_EXEC;
    return ax_map_alloc(as, va, (size_t)len, f);     /* zeroed, owned by the mapping */
}

static int glue_write(void *as, uint64_t va, const void *src, size_t n)
{
    return ax_aspace_copy_to(as, va, src, n);        /* works on read-only pages */
}

static const struct ax_exec_mm_ops glue_ops = { glue_map, glue_write };

int ax_exec_load_aspace(struct ax_aspace *as, const void *img, size_t len,
                        const struct ax_exec_args *args, struct ax_exec_result *res)
{
    struct ax_exec_args a = *args;
    int rr = ax_exec_fill_at_random(a.random);   /* AT_RANDOM, see exec_random.c */
    if (rr) return rr;
    return ax_exec_load(as, &glue_ops, img, len, &a, res);
}
#endif /* AX_EXEC_ENABLE */
