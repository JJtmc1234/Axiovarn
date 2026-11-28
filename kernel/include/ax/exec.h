/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/exec.h - load a static ET_EXEC into a fresh user address space and build the initial stack.
 * Owner: L05-W13. The address space itself belongs to W11 (process model) and physical memory to
 * the T005 allocator behind ax/alloc.h: this file only defines the small interface the loader needs
 * from them, so the loader contains no allocator and no page-table code. */
#ifndef AX_EXEC_H
#define AX_EXEC_H
#include <stddef.h>
#include <stdint.h>
#include "ax/elf.h"

#define AX_USER_STACK_TOP     0x00007ffffffff000ULL
#define AX_USER_STACK_RESERVE (8ULL << 20)       /* address space reserved for the stack */
#define AX_USER_STACK_INITMAP (128ULL << 10)     /* populated at exec; the VM grows the rest */
#define AX_EXEC_MAX_STRINGS   4096               /* argc + envc */
#define AX_EXEC_MAX_ARGBYTES  (128ULL << 10)     /* all argv/envp/execfn bytes */

/* Provided by W11's address-space code (the real binding is wired when T005 lands). */
struct ax_exec_mm_ops {
    /* Map [va, va+len) (page aligned) as zero-filled user pages with AX_PF_* prot. 0 or -errno. */
    int (*map)(void *as, uint64_t va, uint64_t len, uint32_t prot);
    /* Copy n bytes into already mapped user memory at va, regardless of its prot (kernel side write). */
    int (*write)(void *as, uint64_t va, const void *src, size_t n);
};

struct ax_exec_args {
    const char *const *argv;  /* NULL terminated, kernel memory (already copied from the caller) */
    const char *const *envp;  /* NULL terminated, may be NULL */
    const char *execfn;       /* path as passed to execve, AT_EXECFN */
    uint8_t random[16];       /* AT_RANDOM bytes: ax_rng_getrandom(16, 0), INSECURE retry on -EAGAIN (exec_glue.c) */
    uint32_t uid, euid, gid, egid;
};

struct ax_exec_result {
    uint64_t entry;           /* initial rip */
    uint64_t sp;              /* initial rsp, 16-byte aligned, points at argc */
    uint64_t brk_start;
    struct ax_elf_info elf;
};

/* Negative errors (Linux values): -8 ENOEXEC, -7 E2BIG, -12 ENOMEM, or whatever ops->map returns. */
#define AX_EXEC_ENOEXEC (-8)
#define AX_EXEC_E2BIG   (-7)
#define AX_EXEC_EINVAL  (-22)

/* Pure: build the initial stack image for the region [*sp_out, top). The byte for address A is written to
 * buf[len - (top - A)], so buf holds the END of the region. If buf is NULL only *sp_out is computed
 * (size query: image size = top - *sp_out). Returns 0, AX_EXEC_E2BIG, or AX_EXEC_EINVAL (null args,
 * unaligned top, or len smaller than the image). */
int ax_exec_build_stack(const struct ax_elf_info *elf, const struct ax_exec_args *a, uint64_t top,
                        uint8_t *buf, size_t len, uint64_t *sp_out);

/* Validate img, map and fill its PT_LOADs, map and fill the stack. On error the caller destroys the
 * half-built address space (the loader does not unmap). Does not switch to user mode: the caller passes
 * res->entry and res->sp to W12's ring 3 entry. */
int ax_exec_load(void *as, const struct ax_exec_mm_ops *ops, const void *img, size_t len,
                 const struct ax_exec_args *args, struct ax_exec_result *res);

/* Kernel entry point: load into a real address space (ax/paging.h) with AT_RANDOM filled by ax_rng_getrandom (L16, ax/random.h; secure first, AX_RNG_INSECURE retry on -EAGAIN; other errors fail the exec)
 * (args->random is overwritten). On error the caller calls ax_aspace_destroy(as). */
struct ax_aspace;
int ax_exec_load_aspace(struct ax_aspace *as, const void *img, size_t len,
                        const struct ax_exec_args *args, struct ax_exec_result *res);

/* ---- execve glue for W11's struct ax_proc_ops.exec_load ----
 * Reads argv/envp from the CALLING process's user memory (old address space still current), reads
 * the ELF through the file reader below, and loads it into the empty new_as. Signature matches
 * ax_proc_ops.exec_load in ax/proc.h exactly. Returns 0 or -errno: -ENOEXEC bad ELF, -E2BIG too many
 * or too long arguments, -ENOMEM, -EFAULT bad user pointer, -ENOSYS no file reader installed, and
 * whatever the reader returns (-ENOENT, -EACCES, ...). On error new_as is left half built: the caller
 * destroys it (proc_execve does). */
struct ax_proc;
/* AT_RANDOM bytes for one exec (exec_random.c, internal to the loader glue): ax_rng_getrandom(16, 0), INSECURE retry on -EAGAIN
 * with one warning per boot; returns 0 or -errno (exec must then fail). */
int ax_exec_fill_at_random(uint8_t out[16]);

int ax_exec_op_load(struct ax_proc *p, const char *kpath, uint64_t uargv, uint64_t uenvp,
                    struct ax_aspace *new_as, uint64_t *entry, uint64_t *sp);

/* File source, installed once at boot by whoever owns the VFS (L07/W11: ax_proc_read_file). Called with the PROCESS that is
 * exec'ing (the same p ax_exec_op_load received, unchanged) so the reader can check exec permission as that process's
 * credentials. kpath is the global absolute path execve already resolved; the loader does not re-resolve it. Must read the
 * whole regular file at kpath into a buffer from ax_alloc and return 0 with img and len set, or -errno (-ENOENT, -EACCES,
 * -EISDIR...) with img and len UNTOUCHED. The loader frees the buffer with ax_free on success. Until installed,
 * execve returns -ENOSYS. struct ax_proc is opaque here (proc.h is not included). */
typedef int (*ax_exec_file_reader_t)(struct ax_proc *p, const char *kpath, void **img, size_t *len);
void ax_exec_set_file_reader(ax_exec_file_reader_t fn);

#endif
