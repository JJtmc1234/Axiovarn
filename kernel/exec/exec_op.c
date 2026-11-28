/* SPDX-License-Identifier: GPL-3.0-only */
/* execve glue: user argv/envp -> kernel copy -> ELF read -> ax_exec_load_aspace. Owner: L05-W13.
 * Plugs into W11's struct ax_proc_ops.exec_load. See ax/exec.h. */
/* Compiled only with -DAX_EXEC_OP_ENABLE: needs W10 user copies and the VFS reader linked in. Until then
 * the kernel on main must still link, so this unit is empty by default. */
#ifdef AX_EXEC_OP_ENABLE
#include "ax/exec.h"
#include "ax/alloc.h"
#if __has_include(<ax/syscall_dispatch.h>)
#include <ax/syscall_dispatch.h>        /* W10: ax_copy_from_user, ax_strncpy_from_user */
#else
int ax_copy_from_user(void *dst, uint64_t user_src, size_t len);
int64_t ax_strncpy_from_user(char *dst, uint64_t user_src, size_t max);
#endif

#define E_NOSYS (-38)
#define E_NOMEM (-12)
#define E_FAULT (-14)
#define E_NAMETOOLONG (-36)

static ax_exec_file_reader_t file_reader;
void ax_exec_set_file_reader(ax_exec_file_reader_t fn) { file_reader = fn; }

/* Copy a NULL terminated user pointer array of strings into arena. Returns count or -errno.
 * *used grows by the bytes stored. */
static int copy_strvec(uint64_t uvec, char *arena, size_t *used, const char **out, int max_total, int already)
{
    int n = 0;
    if (!uvec) { out[0] = 0; return 0; }
    for (;;) {
        uint64_t uptr;
        int r = ax_copy_from_user(&uptr, uvec + 8ULL * (uint64_t)n, 8);
        if (r) return E_FAULT;
        if (!uptr) break;
        if (already + n >= max_total) return AX_EXEC_E2BIG;
        int64_t l = ax_strncpy_from_user(arena + *used, uptr, AX_EXEC_MAX_ARGBYTES - *used);
        if (l == E_NAMETOOLONG) return AX_EXEC_E2BIG;
        if (l < 0) return (int)l;
        out[n++] = arena + *used;
        *used += (size_t)l + 1;
    }
    out[n] = 0;
    return n;
}

int ax_exec_op_load(struct ax_proc *p, const char *kpath, uint64_t uargv, uint64_t uenvp,
                    struct ax_aspace *new_as, uint64_t *entry, uint64_t *sp)
{
    if (!file_reader) return E_NOSYS;
    if (!uargv) return AX_EXEC_EINVAL;   /* Linux tolerates NULL argv; we require one: musl wants argc >= 1 */

    /* one block: string arena, then argv and envp pointer arrays (+1 NULL each) */
    size_t ptrs = (size_t)(AX_EXEC_MAX_STRINGS + 1);
    size_t total = AX_EXEC_MAX_ARGBYTES + 2 * ptrs * sizeof(char *);
    char *blk = ax_alloc(total);
    if (!blk) return E_NOMEM;
    char *arena = blk;
    const char **argv = (const char **)(blk + AX_EXEC_MAX_ARGBYTES);
    const char **envp = argv + ptrs;
    size_t used = 0;
    void *img = 0; size_t len = 0;
    struct ax_exec_args a = { argv, envp, kpath, {0}, 0, 0, 0, 0 };
    int r = copy_strvec(uargv, arena, &used, argv, AX_EXEC_MAX_STRINGS, 0);
    if (r < 0) goto out;
    int argc = r;
    r = copy_strvec(uenvp, arena, &used, envp, AX_EXEC_MAX_STRINGS, argc);
    if (r < 0) goto out;
    if (argc == 0) { r = AX_EXEC_EINVAL; goto out; }
    r = file_reader(p, kpath, &img, &len);
    if (r < 0) { img = 0; goto out; }   /* reader contract: on error nothing was allocated, so nothing to free */
    if (r > 0) r = 0;
    struct ax_exec_result res;
    r = ax_exec_load_aspace(new_as, img, len, &a, &res);
    if (r == 0) { *entry = res.entry; *sp = res.sp; }
out:
    if (img) ax_free(img);
    ax_free(blk);
    return r;
}
#endif /* AX_EXEC_OP_ENABLE */
