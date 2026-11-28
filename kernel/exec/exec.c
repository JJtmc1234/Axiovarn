/* SPDX-License-Identifier: GPL-3.0-only */
/* Static ET_EXEC loader and initial user stack builder. Owner: L05-W13. See ax/exec.h.
 * Layout and auxv: docs/ELF-USERSPACE-CONTRACT.md sections 2 and 3. Memory comes only from the
 * ax/alloc.h hooks and the caller's ax_exec_mm_ops; no libc. */
/* Compiled only with -DAX_EXEC_ENABLE: needs ax_alloc/ax_page and the paging API linked in (T005). Until then
 * the kernel on main must still link, so this unit is empty by default. */
#ifdef AX_EXEC_ENABLE
#include "ax/exec.h"
#include "ax/alloc.h"

enum { AT_NULL = 0, AT_PHDR = 3, AT_PHENT = 4, AT_PHNUM = 5, AT_PAGESZ = 6, AT_BASE = 7, AT_FLAGS = 8,
       AT_ENTRY = 9, AT_UID = 11, AT_EUID = 12, AT_GID = 13, AT_EGID = 14, AT_PLATFORM = 15,
       AT_CLKTCK = 17, AT_SECURE = 23, AT_RANDOM = 25, AT_EXECFN = 31 };
#define NAUX 15   /* pairs in the table below; AT_EXECFN and AT_NULL are added after it */
#define PAGE AX_ELF_PAGE
#define ERR_NOMEM (-12)

static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static void put64(uint8_t *d, uint64_t v) { for (int i = 0; i < 8; i++) d[i] = (uint8_t)(v >> (8 * i)); }

int ax_exec_build_stack(const struct ax_elf_info *elf, const struct ax_exec_args *a, uint64_t top,
                        uint8_t *buf, size_t len, uint64_t *sp_out)
{
    static const char platform[] = "x86_64";
    uint64_t argc = 0, envc = 0, argb = 0, envb = 0;
    if (!elf || !a || !a->argv || !a->execfn || !sp_out || (top & 15)) return AX_EXEC_EINVAL;
    while (a->argv[argc]) {
        argb += slen(a->argv[argc]) + 1; argc++;
        if (argc > AX_EXEC_MAX_STRINGS || argb > AX_EXEC_MAX_ARGBYTES) return AX_EXEC_E2BIG;
    }
    if (a->envp) while (a->envp[envc]) {
        envb += slen(a->envp[envc]) + 1; envc++;
        if (argc + envc > AX_EXEC_MAX_STRINGS || argb + envb > AX_EXEC_MAX_ARGBYTES) return AX_EXEC_E2BIG;
    }
    uint64_t fnb = slen(a->execfn) + 1;
    if (argb + envb + fnb > AX_EXEC_MAX_ARGBYTES) return AX_EXEC_E2BIG;

    /* Downward: 8 zero bytes, execfn, env strings, argv strings, platform, random, tables. */
    uint64_t fn_a = top - 8 - fnb;
    uint64_t str_a = fn_a - envb - argb;          /* argv strings start here, env strings follow */
    uint64_t plat_a = str_a - sizeof platform;
    uint64_t rnd_a = (plat_a - 16) & ~15ULL;
    uint64_t words = 1 + argc + 1 + envc + 1 + 2 * (uint64_t)(NAUX + 2);
    uint64_t sp = (rnd_a - words * 8) & ~15ULL;
    *sp_out = sp;
    if (!buf) return 0;
    if (top - sp > len) return AX_EXEC_EINVAL;

    uint8_t *img = buf + len - (top - sp);        /* img[0] is the byte at address sp */
    for (uint64_t i = 0; i < top - sp; i++) img[i] = 0;
#define AT(addr) (img + ((addr) - sp))
    uint8_t *w = AT(sp);
    uint64_t sa = str_a;
    put64(w, argc); w += 8;
    for (uint64_t i = 0; i < argc; i++, w += 8) {
        size_t n = slen(a->argv[i]) + 1;
        for (size_t k = 0; k < n; k++) AT(sa)[k] = (uint8_t)a->argv[i][k];
        put64(w, sa); sa += n;
    }
    w += 8;                                        /* argv NULL */
    for (uint64_t i = 0; i < envc; i++, w += 8) {
        size_t n = slen(a->envp[i]) + 1;
        for (size_t k = 0; k < n; k++) AT(sa)[k] = (uint8_t)a->envp[i][k];
        put64(w, sa); sa += n;
    }
    w += 8;                                        /* envp NULL */
    for (size_t k = 0; k < fnb; k++) AT(fn_a)[k] = (uint8_t)a->execfn[k];
    for (size_t k = 0; k < sizeof platform; k++) AT(plat_a)[k] = (uint8_t)platform[k];
    for (int k = 0; k < 16; k++) AT(rnd_a)[k] = a->random[k];

    const uint64_t aux[NAUX][2] = {
        {AT_PHDR, elf->phdr_vaddr}, {AT_PHENT, elf->phent}, {AT_PHNUM, elf->phnum},
        {AT_PAGESZ, PAGE}, {AT_BASE, 0}, {AT_FLAGS, 0}, {AT_ENTRY, elf->entry},
        {AT_UID, a->uid}, {AT_EUID, a->euid}, {AT_GID, a->gid}, {AT_EGID, a->egid},
        {AT_PLATFORM, plat_a}, {AT_CLKTCK, 100}, {AT_SECURE, 0}, {AT_RANDOM, rnd_a},
    };
    for (int i = 0; i < NAUX; i++, w += 16) { put64(w, aux[i][0]); put64(w + 8, aux[i][1]); }
    put64(w, AT_EXECFN); put64(w + 8, fn_a); w += 16;   /* 16th pair */
    /* AT_NULL pair is already zero (image was cleared); w now points at it. */
#undef AT
    return 0;
}

int ax_exec_load(void *as, const struct ax_exec_mm_ops *ops, const void *img, size_t len,
                 const struct ax_exec_args *args, struct ax_exec_result *res)
{
    const uint8_t *im = img;
    int r = ax_elf_parse(img, len, &res->elf);
    if (r) return AX_EXEC_ENOEXEC;

    for (uint32_t i = 0; i < res->elf.nload; i++) {
        const struct ax_elf_seg *s = &res->elf.load[i];
        uint64_t lo = s->vaddr & ~(PAGE - 1), hi = (s->vaddr + s->memsz + PAGE - 1) & ~(PAGE - 1);
        if ((r = ops->map(as, lo, hi - lo, s->flags))) return r;
        if (s->filesz && (r = ops->write(as, s->vaddr, im + s->off, s->filesz))) return r;
        /* map() zero-fills, so the .bss tail and page padding are already zero. */
    }

    uint64_t sp, top = AX_USER_STACK_TOP;
    if ((r = ax_exec_build_stack(&res->elf, args, top, 0, 0, &sp))) return r;
    uint64_t size = top - sp, mapsz = (size + PAGE - 1) & ~(PAGE - 1);
    if (mapsz < AX_USER_STACK_INITMAP) mapsz = AX_USER_STACK_INITMAP;
    if (mapsz > AX_USER_STACK_RESERVE) return AX_EXEC_E2BIG;
    uint8_t *buf = ax_alloc(size);
    if (!buf) return ERR_NOMEM;
    r = ops->map(as, top - mapsz, mapsz, AX_PF_R | AX_PF_W);
    if (!r) r = ax_exec_build_stack(&res->elf, args, top, buf, size, &sp);
    if (!r) r = ops->write(as, sp, buf, size);
    ax_free(buf);
    if (r) return r;
    res->entry = res->elf.entry;
    res->sp = sp;
    res->brk_start = res->elf.brk_start;
    return 0;
}
#endif /* AX_EXEC_ENABLE */
