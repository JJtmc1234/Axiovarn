/* SPDX-License-Identifier: MIT */
/* Host unit tests for kernel/exec (ELF parser, loader, initial stack). HOST-TESTED only.
 * Usage: test_exec FILE.elf...   (each must be a valid static ET_EXEC; mutation tests run on the first)
 * Output uses the AXV-TEST marker format from docs/DECISIONS.md. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ax/exec.h"
#include "ax/paging.h"
#ifdef AX_HAVE_SYSCALL_H
#include <ax/syscall.h>
_Static_assert(AX_EXEC_ENOEXEC == -AX_ENOEXEC, "ENOEXEC");
_Static_assert(AX_EXEC_E2BIG == -AX_E2BIG, "E2BIG");
_Static_assert(AX_EXEC_EINVAL == -AX_EINVAL, "EINVAL");
_Static_assert(-12 == -AX_ENOMEM, "ENOMEM");
#endif

static long live_allocs;   /* ax_alloc minus ax_free: the leak / double-free oracle for the reader tests */
void *ax_alloc(size_t n) { void *p = calloc(1, n ? n : 1); if (p) live_allocs++; return p; }
void ax_free(void *p) { if (p) live_allocs--; free(p); }

/* Fake of L16's ax_rng_getrandom (kernel/include/ax/random.h): modes 0 seeded, 1 unseeded (secure -> -EAGAIN, INSECURE -> bytes),
 * 2 hard error rng_err, 3 unseeded and refuses even INSECURE, 4 short count. Logs every call's flags. */
#include <ax/random.h>
#include <ax/log.h>
#include <stdarg.h>
static int log_warns; static char log_last[160];   /* fake ax_log: counts AX_LOG_WARN lines */
void ax_log(int level, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    if (level == AX_LOG_WARN) { log_warns++; vsnprintf(log_last, sizeof log_last, fmt, ap); }
    va_end(ap);
}
static int rng_mode, rng_err, rng_ncalls; static unsigned rng_flags[8]; static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;
long ax_rng_getrandom(void *buf, size_t n, unsigned flags)
{
    if (rng_ncalls < 8) rng_flags[rng_ncalls] = flags;
    rng_ncalls++;
    if (rng_mode == 2) return rng_err;
    if (rng_mode == 3 || (rng_mode == 1 && !(flags & AX_RNG_INSECURE))) return -AX_EAGAIN;
    if (rng_mode == 4) return (long)n / 2;
    uint8_t *p = buf; for (size_t i = 0; i < n; i++) { rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL; p[i] = (uint8_t)(rng_state >> 56) | 1; }
    return (long)n;
}

static int npass, nfail;
#define CHECK(suite, name, cond) do { if (cond) { printf("AXV-TEST PASS %s.%s\n", suite, name); npass++; } \
    else { printf("AXV-TEST FAIL %s.%s (%s:%d)\n", suite, name, __FILE__, __LINE__); nfail++; } } while (0)

/* fake address space: regions of page-aligned zeroed memory with recorded prot */
struct reg { uint64_t va, len; uint32_t prot; uint8_t *mem; };
struct fas { struct reg r[64]; int n; int fail_map_at; };

static int f_map(void *as, uint64_t va, uint64_t len, uint32_t prot) {
    struct fas *f = as;
    if (f->fail_map_at >= 0 && f->n == f->fail_map_at) return -12;
    if ((va | len) & 4095) return -22;
    for (int i = 0; i < f->n; i++) if (va < f->r[i].va + f->r[i].len && f->r[i].va < va + len) return -22; /* overlap */
    if (f->n == 64) return -12;
    f->r[f->n++] = (struct reg){va, len, prot, calloc(1, len)};
    return 0;
}
static uint8_t *f_at(struct fas *f, uint64_t va, size_t n) {
    for (int i = 0; i < f->n; i++)
        if (va >= f->r[i].va && va + n <= f->r[i].va + f->r[i].len) return f->r[i].mem + (va - f->r[i].va);
    return NULL;
}
static int f_write(void *as, uint64_t va, const void *src, size_t n) {
    uint8_t *d = f_at(as, va, n); if (!d) return -14; memcpy(d, src, n); return 0;
}
static const struct ax_exec_mm_ops OPS = { f_map, f_write };
static void f_free(struct fas *f) { for (int i = 0; i < f->n; i++) free(f->r[i].mem); }

/* stand-ins for L04's ax_map_alloc / ax_aspace_copy_to, backed by the fake address space */
int ax_map_alloc(struct ax_aspace *as, uint64_t virt, size_t len, uint32_t flags) {
    uint32_t prot = AX_PF_R | ((flags & AX_MAP_WRITE) ? AX_PF_W : 0) | ((flags & AX_MAP_EXEC) ? AX_PF_X : 0);
    if (!(flags & AX_MAP_USER)) return -22;               /* glue must always request USER */
    return f_map((void *)as, virt, len, prot);
}
int ax_aspace_copy_to(struct ax_aspace *as, uint64_t dst, const void *src, size_t n) { return f_write((void *)as, dst, src, n); }

static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static uint8_t *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n); if (fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f); *len = n; return b;
}

static void test_real(const char *path)
{
    char suite[300]; snprintf(suite, sizeof suite, "exec.real.%s", strrchr(path, '/') ? strrchr(path, '/') + 1 : path);
    size_t len; uint8_t *img = slurp(path, &len);
    CHECK(suite, "read", img != NULL); if (!img) return;
    printf("AXV-TEST BEGIN %s\n", suite);
    struct ax_elf_info in;
    int r = ax_elf_parse(img, len, &in);
    CHECK(suite, "parse", r == 0);
    if (r) { printf("# parse error: %s\n", ax_elf_strerror(r)); free(img); return; }
    printf("# entry=%#llx phdr=%#llx phnum=%u nload=%u brk=%#llx tls=%d\n", (unsigned long long)in.entry,
           (unsigned long long)in.phdr_vaddr, in.phnum, in.nload, (unsigned long long)in.brk_start, in.has_tls);

    const char *argv[] = { "/bin/prog", "arg one", "", NULL };
    const char *envp[] = { "PATH=/bin", "HOME=/", NULL };
    struct ax_exec_args a = { argv, envp, "/bin/prog", {0}, 1000, 1000, 1000, 1000 };
    for (int i = 0; i < 16; i++) a.random[i] = (uint8_t)(0xA0 + i);
    struct fas f = { .n = 0, .fail_map_at = -1 };
    struct ax_exec_result res;
    r = ax_exec_load(&f, &OPS, img, len, &a, &res);
    CHECK(suite, "load", r == 0); if (r) { printf("# load error %d\n", r); free(img); return; }

    /* segments: file bytes present, bss zero, prot matches */
    int seg_ok = 1, bss_ok = 1, prot_ok = 1;
    for (uint32_t i = 0; i < in.nload; i++) {
        const struct ax_elf_seg *s = &in.load[i];
        uint8_t *m = f_at(&f, s->vaddr, s->memsz);
        if (!m || memcmp(m, img + s->off, s->filesz)) seg_ok = 0;
        else for (uint64_t k = s->filesz; k < s->memsz; k++) if (m[k]) bss_ok = 0;
        for (int j = 0; j < f.n; j++) if (s->vaddr >= f.r[j].va && s->vaddr < f.r[j].va + f.r[j].len && f.r[j].prot != s->flags) prot_ok = 0;
    }
    CHECK(suite, "segments_match_file", seg_ok); CHECK(suite, "bss_zero", bss_ok); CHECK(suite, "prot", prot_ok);
    CHECK(suite, "entry_sp", res.entry == in.entry && (res.sp & 15) == 0 && res.sp < AX_USER_STACK_TOP);

    /* walk the stack exactly as musl's _start/__init_libc would */
    const uint8_t *sp = f_at(&f, res.sp, 8);
    CHECK(suite, "sp_mapped", sp != NULL); if (!sp) { free(img); return; }
    uint64_t argc = rd64(sp);
    CHECK(suite, "argc", argc == 3);
    int args_ok = 1;
    for (uint64_t i = 0; i < argc; i++) { uint64_t p = rd64(sp + 8 + 8 * i); const uint8_t *s = f_at(&f, p, 1); if (!s || strcmp((const char *)s, argv[i])) args_ok = 0; }
    CHECK(suite, "argv_strings", args_ok);
    CHECK(suite, "argv_null", rd64(sp + 8 + 8 * argc) == 0);
    const uint8_t *e = sp + 8 + 8 * (argc + 1);
    int env_ok = 1, envc = 0;
    for (; rd64(e); e += 8, envc++) { const uint8_t *s = f_at(&f, rd64(e), 1); if (!s || envc >= 2 || strcmp((const char *)s, envp[envc])) env_ok = 0; }
    CHECK(suite, "envp", env_ok && envc == 2);
    e += 8;
    int seen[40] = {0}; uint64_t val[40] = {0}; int terminated = 0;
    for (int i = 0; i < 40; i++, e += 16) { uint64_t t = rd64(e); if (t == 0) { terminated = 1; break; } if (t < 40) { seen[t] = 1; val[t] = rd64(e + 8); } }
    CHECK(suite, "auxv_terminated", terminated);
    CHECK(suite, "auxv_required", seen[3] && seen[4] && seen[5] && seen[6] && seen[23] && seen[25]);
    CHECK(suite, "auxv_values", val[3] == in.phdr_vaddr && val[4] == 56 && val[5] == in.phnum && val[6] == 4096 && val[9] == in.entry && val[23] == 0 && val[7] == 0);
    const uint8_t *ph = f_at(&f, val[3], 56 * (size_t)in.phnum);
    CHECK(suite, "at_phdr_readable_phdrs", ph && !memcmp(ph, img + rd64(img + 32), 56 * (size_t)in.phnum));
    const uint8_t *rnd = f_at(&f, val[25], 16);
    CHECK(suite, "at_random", rnd && !memcmp(rnd, a.random, 16));
    const uint8_t *fn = f_at(&f, val[31], 1);
    CHECK(suite, "at_execfn", fn && !strcmp((const char *)fn, "/bin/prog"));
    CHECK(suite, "stack_top_zero", rd64(f_at(&f, AX_USER_STACK_TOP - 8, 8)) == 0);
    /* strings must all lie below the zero qword and tables below strings */
    CHECK(suite, "stack_prot_rw_noexec", f.r[f.n - 1].prot == (AX_PF_R | AX_PF_W));
    printf("AXV-TEST END %s\n", suite);
    f_free(&f); free(img);
}

static void expect(const char *name, uint8_t *img, size_t len, int want)
{
    struct ax_elf_info in; int r = ax_elf_parse(img, len, &in);
    char n[80]; snprintf(n, sizeof n, "%s", name);
    if (r != want) printf("# %s: got %d (%s), wanted %d\n", name, r, ax_elf_strerror(r), want);
    CHECK("exec.reject", n, r == want);
    if (want < 0) {   /* the kernel entry point maps EVERY parse error to -ENOEXEC and maps nothing (the first-user boot returns this errno) */
        const char *av[] = { "/init", NULL }; struct ax_exec_args ea = { av, NULL, "/init", {0}, 0, 0, 0, 0 };
        struct fas f = { .n = 0, .fail_map_at = -1 }; struct ax_exec_result er;
        int lr = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &ea, &er);
        snprintf(n, sizeof n, "%s_load_is_enoexec_nothing_mapped", name);
        if (lr != AX_EXEC_ENOEXEC || f.n != 0) printf("# %s: load returned %d, mapped %d\n", name, lr, (int)f.n);
        CHECK("exec.reject", n, lr == AX_EXEC_ENOEXEC && f.n == 0);
        f_free(&f);
    }
}
static void p16(uint8_t *b, size_t o, uint16_t v) { memcpy(b + o, &v, 2); }
static void p32(uint8_t *b, size_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void p64(uint8_t *b, size_t o, uint64_t v) { memcpy(b + o, &v, 8); }

static void test_reject(const uint8_t *orig, size_t len)
{
    printf("AXV-TEST BEGIN exec.reject\n");
    uint8_t *b = malloc(len);
    uint64_t phoff = rd64(orig + 32); unsigned phnum = orig[56] | (orig[57] << 8);
    unsigned iload = 99, igs = 99;
    for (unsigned i = 0; i < phnum; i++) { uint32_t t; memcpy(&t, orig + phoff + 56 * i, 4); if (t == 1 && iload == 99) iload = i; if (t == 0x6474e551u) igs = i; }
    #define PH(i) (phoff + 56 * (size_t)(i))
    memcpy(b, orig, len); expect("baseline_ok", b, len, 0);
    expect("empty", b, 0, AX_ELF_E_TRUNC);
    expect("truncated_header", b, 40, AX_ELF_E_TRUNC);
    expect("truncated_phdrs", b, phoff + 10, AX_ELF_E_TRUNC);
    memcpy(b, orig, len); b[1] = 'X'; expect("bad_magic", b, len, AX_ELF_E_MAGIC);
    memcpy(b, orig, len); b[4] = 1; expect("elf32", b, len, AX_ELF_E_CLASS);
    memcpy(b, orig, len); b[5] = 2; expect("big_endian", b, len, AX_ELF_E_CLASS);
    memcpy(b, orig, len); b[7] = 9; expect("osabi", b, len, AX_ELF_E_OSABI);
    memcpy(b, orig, len); p16(b, 16, 3); expect("et_dyn", b, len, AX_ELF_E_TYPE);
    memcpy(b, orig, len); p16(b, 18, 183); expect("aarch64", b, len, AX_ELF_E_MACHINE);
    /* the first-user QEMU cases (tests/qemu/first-user): distinct parser codes here, all -ENOEXEC at the kernel entry */
    memcpy(b, orig, len); p64(b, 24, 0xffffffff80001000ULL); expect("entry_in_kernel_half", b, len, AX_ELF_E_ENTRY);
    memcpy(b, orig, len); p64(b, 24, 0x0001000000000000ULL); expect("entry_noncanonical", b, len, AX_ELF_E_ENTRY);
    memcpy(b, orig, len); expect("truncated_0x120", b, len < 0x120 ? len : 0x120, len > 0x120 ? AX_ELF_E_TRUNC : 0);
    memcpy(b, orig, len); for (unsigned i = 0; i < phnum; i++) p32(b, PH(i), 0); expect("all_phdrs_pt_null", b, len, AX_ELF_E_NOLOAD);
    memcpy(b, orig, len); p16(b, 54, 32); expect("bad_phentsize", b, len, AX_ELF_E_PHDR);
    memcpy(b, orig, len); p16(b, 56, 0); expect("zero_phnum", b, len, AX_ELF_E_PHDR);
    memcpy(b, orig, len); p64(b, 32, ~0ULL - 20); expect("phoff_overflow", b, len, AX_ELF_E_PHDR);
    memcpy(b, orig, len); p32(b, PH(iload), 3); expect("pt_interp", b, len, AX_ELF_E_DYNAMIC);
    memcpy(b, orig, len); p32(b, PH(iload), 2); expect("pt_dynamic", b, len, AX_ELF_E_DYNAMIC);
    memcpy(b, orig, len); p64(b, PH(iload) + 32, rd64(orig + PH(iload) + 40) + 1); expect("filesz_gt_memsz", b, len, AX_ELF_E_SEGSIZE);
    memcpy(b, orig, len); p64(b, PH(iload) + 8, len); expect("file_range_outside", b, len, AX_ELF_E_SEGSIZE);
    memcpy(b, orig, len); p64(b, PH(iload) + 8, ~0ULL - 4); p64(b, PH(iload) + 32, 100); expect("offset_overflow", b, len, AX_ELF_E_SEGSIZE);
    memcpy(b, orig, len); p64(b, PH(iload) + 40, ~0ULL - 8); p64(b, PH(iload) + 32, 0); expect("memsz_overflow", b, len, AX_ELF_E_SEGSIZE);
    memcpy(b, orig, len); p64(b, PH(iload) + 48, 3); expect("align_not_pow2", b, len, AX_ELF_E_ALIGN);
    memcpy(b, orig, len); p64(b, PH(iload) + 16, rd64(orig + PH(iload) + 16) + 8); p64(b, PH(iload) + 24, rd64(orig + PH(iload) + 24) + 8); expect("vaddr_offset_incongruent", b, len, AX_ELF_E_ALIGN);
    memcpy(b, orig, len); p64(b, PH(iload) + 16, 0x1000); p64(b, PH(iload) + 8, 0); expect("below_user_lo_or_entry", b, len, AX_ELF_E_RANGE);
    memcpy(b, orig, len); p64(b, PH(iload) + 8, 0); p64(b, PH(iload) + 16, 0x00007fffffffe000ULL); p64(b, PH(iload) + 32, 0x100); p64(b, PH(iload) + 40, 0x3000); expect("above_user_hi", b, len, AX_ELF_E_RANGE);
    memcpy(b, orig, len); p32(b, PH(iload) + 4, 7); expect("rwx_segment", b, len, AX_ELF_E_WX);
    memcpy(b, orig, len); p32(b, PH(igs), 0x6474e552u); expect("no_gnu_stack", b, len, AX_ELF_E_STACK);
    memcpy(b, orig, len); p32(b, PH(igs) + 4, 7); expect("exec_stack", b, len, AX_ELF_E_STACK);
    memcpy(b, orig, len); p64(b, 24, 0x10); expect("entry_outside", b, len, AX_ELF_E_ENTRY);
    memcpy(b, orig, len); for (unsigned i = 0; i < phnum; i++) { uint32_t t; memcpy(&t, orig + PH(i), 4); if (t == 1) p32(b, PH(i), 4); } expect("no_load", b, len, AX_ELF_E_NOLOAD);
    printf("AXV-TEST END exec.reject\n");
    free(b);
}


/* ---- synthetic ELFs: regression cases for W14's findings ---- */
struct ph { uint32_t type, flags; uint64_t off, va, filesz, memsz, align; };
static size_t mk_elf(uint8_t *b, size_t size, const struct ph *ph, int n, uint64_t entry)
{
    memset(b, 0, size);
    memcpy(b, "\x7f" "ELF", 4); b[4] = 2; b[5] = 1; b[6] = 1;
    p16(b, 16, 2); p16(b, 18, 62); p32(b, 20, 1); p64(b, 24, entry); p64(b, 32, 64);
    p16(b, 52, 64); p16(b, 54, 56); p16(b, 56, (uint16_t)n);
    for (int i = 0; i < n; i++) {
        uint8_t *h = b + 64 + 56 * (size_t)i;
        p32(h, 0, ph[i].type); p32(h, 4, ph[i].flags); p64(h, 8, ph[i].off); p64(h, 16, ph[i].va);
        p64(h, 24, ph[i].va); p64(h, 32, ph[i].filesz); p64(h, 40, ph[i].memsz); p64(h, 48, ph[i].align);
    }
    return size;
}
static int synth_parse(int nnotes, uint64_t entry, uint64_t memsz, uint64_t filesz, const struct ph *tls, uint64_t va)
{
    static uint8_t b[0x4000];
    struct ph ph[160]; int n = 0;
    ph[n++] = (struct ph){ 1, AX_PF_R | AX_PF_X, 0, va, filesz, memsz, 0x1000 };
    ph[n++] = (struct ph){ 0x6474e551u, AX_PF_R | AX_PF_W, 0, 0, 0, 0, 16 };
    if (tls) ph[n++] = *tls;
    for (int i = 0; i < nnotes; i++) ph[n++] = (struct ph){ 4, AX_PF_R, 0x1000, va + 0x1000, 0x20, 0x20, 4 };
    mk_elf(b, sizeof b, ph, n, entry);
    struct ax_elf_info in; return ax_elf_parse(b, filesz < sizeof b ? sizeof b : filesz, &in);
}
static void test_synth(void)
{
    printf("AXV-TEST BEGIN exec.synth\n");
    const uint64_t va = 0x400000;
    CHECK("exec.synth", "baseline_ok", synth_parse(0, va + 0x80, 0x2000, 0x2000, NULL, va) == 0);
    /* W14 finding 1: many harmless PT_NOTEs are fine up to the scan limit */
    CHECK("exec.synth", "17_phdrs_ok", synth_parse(15, va + 0x80, 0x2000, 0x2000, NULL, va) == 0);
    CHECK("exec.synth", "128_phdrs_ok", synth_parse(126, va + 0x80, 0x2000, 0x2000, NULL, va) == 0);
    CHECK("exec.synth", "129_phdrs_rejected", synth_parse(127, va + 0x80, 0x2000, 0x2000, NULL, va) == AX_ELF_E_PHDR);
    /* W14 finding 2: entry in the zero-filled tail is rejected */
    CHECK("exec.synth", "entry_in_bss_tail_rejected", synth_parse(0, va + 0x1800, 0x3000, 0x1000, NULL, va) == AX_ELF_E_ENTRY);
    CHECK("exec.synth", "entry_last_file_byte_ok", synth_parse(0, va + 0xfff, 0x3000, 0x1000, NULL, va) == 0);
    CHECK("exec.synth", "entry_at_filesz_rejected", synth_parse(0, va + 0x1000, 0x3000, 0x1000, NULL, va) == AX_ELF_E_ENTRY);
    /* W14 finding 3: PT_TLS init image must be file-backed inside a PT_LOAD */
    struct ph tls_in = { 7, AX_PF_R, 0, va + 0x100, 0x20, 0x40, 8 };
    struct ph tls_out = { 7, AX_PF_R, 0, va + 0x100000, 0x20, 0x40, 8 };
    struct ph tls_tail = { 7, AX_PF_R, 0, va + 0x1f00, 0x100, 0x200, 8 };   /* image ends exactly at filesz */
    struct ph tls_bss = { 7, AX_PF_R, 0, va + 0x2800, 0x20, 0x40, 8 };      /* in memsz tail only */
    struct ph tls_empty = { 7, AX_PF_R, 0, va + 0x100000, 0, 0x40, 8 };     /* no init image: nothing to check */
    struct ph tls_wrap = { 7, AX_PF_R, 0, ~0ULL - 8, 0x20, 0x40, 8 };
    CHECK("exec.synth", "tls_inside_load_ok", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_in, va) == 0);
    CHECK("exec.synth", "tls_outside_load_rejected", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_out, va) == AX_ELF_E_TLS);
    CHECK("exec.synth", "tls_ends_at_filesz_ok", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_tail, va) == 0);
    CHECK("exec.synth", "tls_in_bss_tail_rejected", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_bss, va) == AX_ELF_E_TLS);
    CHECK("exec.synth", "tls_no_image_ok", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_empty, va) == 0);
    CHECK("exec.synth", "tls_vaddr_wrap_rejected", synth_parse(0, va + 0x80, 0x3000, 0x2000, &tls_wrap, va) == AX_ELF_E_TLS);
    /* stack reserve: a segment in the stack region is ENOEXEC at parse time, not a later map failure */
    CHECK("exec.synth", "segment_in_stack_reserve_rejected", synth_parse(0, 0x7fffff800000ULL, 0x1000, 0x1000, NULL, 0x7fffff800000ULL) == AX_ELF_E_RANGE);
    CHECK("exec.synth", "segment_just_below_reserve_ok", synth_parse(0, 0x7fffff7fe000ULL, 0x1000, 0x1000, NULL, 0x7fffff7fe000ULL) == 0);
    printf("AXV-TEST END exec.synth\n");
}

static void test_stack_limits(void)
{
    printf("AXV-TEST BEGIN exec.stack\n");
    struct ax_elf_info in; memset(&in, 0, sizeof in); in.phent = 56; in.phnum = 1; in.entry = 0x401000; in.phdr_vaddr = 0x400040;
    char *big = malloc(AX_EXEC_MAX_ARGBYTES + 10); memset(big, 'a', AX_EXEC_MAX_ARGBYTES + 9); big[AX_EXEC_MAX_ARGBYTES + 9] = 0;
    const char *argv_big[] = { big, NULL }; const char *argv_ok[] = { "x", NULL };
    struct ax_exec_args a = { argv_big, NULL, "/x", {0}, 0, 0, 0, 0 };
    uint64_t sp;
    CHECK("exec.stack", "e2big_bytes", ax_exec_build_stack(&in, &a, AX_USER_STACK_TOP, NULL, 0, &sp) == AX_EXEC_E2BIG);
    const char **many = calloc(AX_EXEC_MAX_STRINGS + 2, sizeof *many);
    for (int i = 0; i < AX_EXEC_MAX_STRINGS + 1; i++) many[i] = "a";
    a.argv = many; CHECK("exec.stack", "e2big_count", ax_exec_build_stack(&in, &a, AX_USER_STACK_TOP, NULL, 0, &sp) == AX_EXEC_E2BIG);
    a.argv = argv_ok; uint8_t tiny[16];
    CHECK("exec.stack", "buf_too_small", ax_exec_build_stack(&in, &a, AX_USER_STACK_TOP, tiny, sizeof tiny, &sp) == AX_EXEC_EINVAL);
    CHECK("exec.stack", "unaligned_top", ax_exec_build_stack(&in, &a, AX_USER_STACK_TOP - 8, NULL, 0, &sp) == AX_EXEC_EINVAL);
    a.argv = NULL; CHECK("exec.stack", "null_argv", ax_exec_build_stack(&in, &a, AX_USER_STACK_TOP, NULL, 0, &sp) == AX_EXEC_EINVAL);
    /* sp alignment for every argv/env length mod 16 */
    int align_ok = 1;
    for (int n = 0; n < 40; n++) {
        char s[64]; memset(s, 'z', n); s[n] = 0; const char *av[] = { s, s, NULL }, *ev[] = { s, NULL };
        struct ax_exec_args b = { av, n & 1 ? ev : NULL, s, {0}, 0, 0, 0, 0 };
        if (ax_exec_build_stack(&in, &b, AX_USER_STACK_TOP, NULL, 0, &sp) || (sp & 15)) align_ok = 0;
    }
    CHECK("exec.stack", "sp_16_aligned_all_lengths", align_ok);
    printf("AXV-TEST END exec.stack\n");
    free(big); free(many);
}

static void test_load_failures(const char *path)
{
    size_t len; uint8_t *img = slurp(path, &len);
    printf("AXV-TEST BEGIN exec.loadfail\n");
    const char *argv[] = { "p", NULL }; struct ax_exec_args a = { argv, NULL, "p", {0}, 0, 0, 0, 0 };
    struct ax_exec_result res; int ok = 1;
    for (int k = 0; k < 5; k++) {   /* fixture: 4 PT_LOAD maps + 1 stack map; fail the k-th map call: loader must report the error, not crash */
        struct fas f = { .n = 0, .fail_map_at = k };
        int r = ax_exec_load(&f, &OPS, img, len, &a, &res);
        if (r != -12) ok = 0;
        f_free(&f);
    }
    CHECK("exec.loadfail", "map_failure_propagates", ok);
    struct fas f = { .n = 0, .fail_map_at = -1 };
    CHECK("exec.loadfail", "garbage_is_enoexec", ax_exec_load(&f, &OPS, "not an elf at all, just text........................................................", 70, &a, &res) == AX_EXEC_ENOEXEC && f.n == 0);
    printf("AXV-TEST END exec.loadfail\n");
    free(img);
}

static void test_glue(const char *path)
{
    size_t len; uint8_t *img = slurp(path, &len);
    printf("AXV-TEST BEGIN exec.glue\n");
    const char *argv[] = { "p", NULL }; struct ax_exec_args a = { argv, NULL, "p", {0}, 0, 0, 0, 0 };
    uint8_t rnd[2][16];
    for (int k = 0; k < 2; k++) {
        struct fas f = { .n = 0, .fail_map_at = -1 }; struct ax_exec_result res;
        int r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.glue", k ? "load_second" : "load_first", r == 0);
        if (r) continue;
        struct ax_elf_info in; ax_elf_parse(img, len, &in);
        int prot_ok = 1;
        for (uint32_t i = 0; i < in.nload; i++) for (int j = 0; j < f.n; j++)
            if (in.load[i].vaddr >= f.r[j].va && in.load[i].vaddr < f.r[j].va + f.r[j].len && f.r[j].prot != in.load[i].flags) prot_ok = 0;
        CHECK("exec.glue", k ? "prot_second" : "prot_first", prot_ok);
        const uint8_t *sp = f_at(&f, res.sp, 8); uint64_t argc = rd64(sp);
        const uint8_t *e = sp + 8 + 8 * (argc + 1) + 8; uint64_t rp = 0;
        for (; rd64(e); e += 16) if (rd64(e) == 25) rp = rd64(e + 8);
        const uint8_t *rb = rp ? f_at(&f, rp, 16) : NULL;
        CHECK("exec.glue", k ? "random_present_second" : "random_present_first", rb != NULL);
        if (rb) memcpy(rnd[k], rb, 16);
        f_free(&f);
    }
    static const uint8_t zero[16];
    CHECK("exec.glue", "random_not_zero_and_varies", memcmp(rnd[0], zero, 16) && memcmp(rnd[0], rnd[1], 16));
    /* AT_RANDOM source: ax_rng_getrandom(buf, 16, 0), retry with AX_RNG_INSECURE on -EAGAIN, other errors fail the exec */
    {
        struct ax_exec_result res; struct fas f;
        rng_mode = 0; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        int r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "seeded_one_call_flags_0_no_warning", r == 0 && rng_ncalls == 1 && rng_flags[0] == 0 && log_warns == 0);
        f_free(&f);
#ifndef AX_TEST_EXPECT_INSECURE   /* DEFAULT policy (no AX_EXEC_INSECURE_AT_RANDOM): unseeded pool refuses the exec */
        rng_mode = 1; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "default_unseeded_refuses_eagain_no_insecure_call", r == -AX_EAGAIN && rng_ncalls == 1 && rng_flags[0] == 0 && f.n == 0 && log_warns == 0);
        f_free(&f);
#else
        rng_mode = 1; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "unseeded_retries_with_insecure", r == 0 && rng_ncalls == 2 && rng_flags[0] == 0 && rng_flags[1] == AX_RNG_INSECURE);
        CHECK("exec.rng", "unseeded_warns_once_exact_text", log_warns == 1 && !strcmp(log_last, "exec: AT_RANDOM from an unseeded pool (insecure bytes)"));
        f_free(&f);
        rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "second_unseeded_exec_does_not_warn_again", r == 0 && rng_ncalls == 2 && log_warns == 1);
        f_free(&f);
        /* negative control: a source that refuses INSECURE too must make the exec fail with -EAGAIN (proves the checks above can fail) */
        rng_mode = 3; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "negative_control_unseeded_even_insecure_fails_eagain", r == -AX_EAGAIN && rng_ncalls == 2 && f.n == 0 && log_warns == 1);
        f_free(&f);
#endif
        rng_mode = 2; rng_err = -AX_EINVAL; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "hard_error_passed_through_nothing_mapped", r == -AX_EINVAL && rng_ncalls == 1 && f.n == 0);
        f_free(&f);
        rng_mode = 4; rng_ncalls = 0; f = (struct fas){ .n = 0, .fail_map_at = -1 };
        r = ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &a, &res);
        CHECK("exec.rng", "short_count_is_eio_nothing_mapped", r == -AX_EIO && f.n == 0);
        f_free(&f);
        rng_mode = 0;
    }
    /* execve-side error mapping through the kernel entry point */
    {
        struct fas f = { .n = 0, .fail_map_at = -1 }; struct ax_exec_result res;
        char *big = malloc(AX_EXEC_MAX_ARGBYTES + 2); memset(big, 'a', AX_EXEC_MAX_ARGBYTES + 1); big[AX_EXEC_MAX_ARGBYTES + 1] = 0;
        const char *bigv[] = { big, NULL }; struct ax_exec_args b = { bigv, NULL, "p", {0}, 0, 0, 0, 0 };
        CHECK("exec.glue", "oversize_args_e2big", ax_exec_load_aspace((struct ax_aspace *)&f, img, len, &b, &res) == AX_EXEC_E2BIG);
        free(big); f_free(&f);
        struct fas g = { .n = 0, .fail_map_at = 0 };
        CHECK("exec.glue", "map_fail_enomem", ax_exec_load_aspace((struct ax_aspace *)&g, img, len, &a, &res) == -12); f_free(&g);
        struct fas h = { .n = 0, .fail_map_at = -1 };
        CHECK("exec.glue", "not_elf_enoexec", ax_exec_load_aspace((struct ax_aspace *)&h, "garbage garbage garbage garbage garbage garbage garbage garbage garbage garbage", 70, &a, &res) == AX_EXEC_ENOEXEC); f_free(&h);
    }
    printf("AXV-TEST END exec.glue\n");
    free(img);
}

/* fake calling-process user memory for ax_exec_op_load: flat buffer at UBASE */
#define UBASE 0x10000ULL
#define USZ (1u << 20)
static uint8_t *umem; static size_t uoff;
int ax_copy_from_user(void *dst, uint64_t src, size_t n) {
    if (src < UBASE || src - UBASE > USZ || n > USZ - (src - UBASE)) return -14;
    memcpy(dst, umem + (src - UBASE), n); return 0;
}
int64_t ax_strncpy_from_user(char *dst, uint64_t src, size_t max) {
    if (src < UBASE || src - UBASE >= USZ) return -14;
    for (size_t i = 0; i < max; i++) {
        if (src - UBASE + i >= USZ) return -14;
        dst[i] = (char)umem[src - UBASE + i];
        if (!dst[i]) return (int64_t)i;
    }
    return -36;
}
static uint64_t ustr(const char *s) { uint64_t a = UBASE + uoff; memcpy(umem + uoff, s, strlen(s) + 1); uoff += strlen(s) + 1; return a; }
static uint64_t uvec(const char *const *v, int n) {   /* n strings then NULL */
    uint64_t sa[n + 1]; for (int i = 0; i < n; i++) sa[i] = ustr(v[i]); sa[n] = 0;
    uoff = (uoff + 7) & ~7u; uint64_t a = UBASE + uoff; memcpy(umem + uoff, sa, 8 * (n + 1)); uoff += 8 * (n + 1); return a;
}
static const uint8_t *reader_src; static size_t reader_len; static int reader_rc;
struct ax_proc { int pid; };   /* opaque in the kernel code under test; the tests only compare addresses */
static struct ax_proc the_proc = { 42 }, other_proc = { 43 };
static struct ax_proc *seen_p; static int reader_calls;
static int test_reader(struct ax_proc *p, const char *path, void **img, size_t *len) {
    (void)path; seen_p = p; reader_calls++; if (reader_rc) return reader_rc;
    *img = malloc(reader_len); memcpy(*img, reader_src, reader_len); *len = reader_len; return 0;
}


/* Reader contract of L07-W14 (docs/fs/EXEC-READER.md, agent/L07-W14 48e97ffb): success => *img is an ax_alloc buffer with the
 * whole file, *len its length, THE LOADER FREES; any error => *img and *len untouched, nothing allocated; a 0-byte file is a
 * success with *len == 0 and a valid buffer; relative path => -EINVAL; directory/device/no x bit => -EACCES; > 64 MiB => -EFBIG. */
static const uint8_t *cr_src; static size_t cr_len; static int cr_mode;   /* 0 ok, 1 zero-length, 2 error cr_err, 3 VIOLATING error */
static int cr_err; static void *cr_leak;
static int contract_reader(struct ax_proc *p, const char *path, void **img, size_t *len)
{
    seen_p = p; reader_calls++;
    if (path[0] != '/') return -22;
    if (cr_mode == 2) return cr_err;
    if (cr_mode == 3) { cr_leak = ax_alloc(8); *img = cr_leak; *len = 99; return -5; }   /* breaks "untouched on error" */
    size_t n = cr_mode == 1 ? 0 : cr_len; void *b = ax_alloc(n ? n : 1);
    if (!b) return -12;
    if (n) memcpy(b, cr_src, n);
    *img = b; *len = n; return 0;
}
/* the oracle: preload sentinels, call, require them untouched when the reader reports an error */
static int reader_leaves_outputs_on_error(ax_exec_file_reader_t rd, const char *path)
{
    void *img = (void *)0x1234; size_t len = 77; int r = rd(NULL, path, &img, &len);
    return r >= 0 || (img == (void *)0x1234 && len == 77);
}
static void test_reader_contract(uint8_t *elf, size_t len, uint64_t uav, uint64_t uev)
{
    printf("AXV-TEST BEGIN exec.reader\n");
    uint64_t entry, sp; struct fas f = { .n = 0, .fail_map_at = -1 };
    ax_exec_set_file_reader(contract_reader); cr_src = elf; cr_len = len;
    long base = live_allocs;
    cr_mode = 0; int r = ax_exec_op_load(&the_proc, "/bin/x", uav, uev, (struct ax_aspace *)&f, &entry, &sp);
    CHECK("exec.reader", "success_loader_frees_img", r == 0 && live_allocs == base);
    f_free(&f);
    /* the PROCESS reaches the reader unchanged (so the reader can check exec permission as that process's creds) */
    {
        struct fas pf = { .n = 0, .fail_map_at = -1 }; cr_mode = 0; seen_p = NULL; reader_calls = 0;
        int pr = ax_exec_op_load(&other_proc, "/bin/x", uav, uev, (struct ax_aspace *)&pf, &entry, &sp);
        CHECK("exec.reader", "reader_gets_the_calling_process", pr == 0 && reader_calls == 1 && seen_p == &other_proc);
        f_free(&pf); struct fas nf = { .n = 0, .fail_map_at = -1 }; seen_p = (struct ax_proc *)0x1; reader_calls = 0;
        pr = ax_exec_op_load(NULL, "/bin/x", uav, uev, (struct ax_aspace *)&nf, &entry, &sp);
        /* negative control: a loader that dropped or replaced p (here: a NULL passed in) would NOT satisfy the check above */
        CHECK("exec.reader", "negative_control_null_p_fails_the_process_check", pr == 0 && seen_p == NULL && seen_p != &other_proc);
        f_free(&nf);
    }
    struct fas g = { .n = 0, .fail_map_at = -1 };
    cr_mode = 1; r = ax_exec_op_load(&the_proc, "/bin/x", uav, uev, (struct ax_aspace *)&g, &entry, &sp);
    CHECK("exec.reader", "zero_length_is_enoexec", r == AX_EXEC_ENOEXEC);
    CHECK("exec.reader", "zero_length_buffer_freed", live_allocs == base);
    static const int errs[] = { -13, -2, -20, -40, -27, -12, -22 };   /* EACCES ENOENT ENOTDIR ELOOP EFBIG ENOMEM EINVAL */
    int ok = 1; for (unsigned i = 0; i < sizeof errs / sizeof *errs; i++) {
        cr_mode = 2; cr_err = errs[i];
        ok &= ax_exec_op_load(&the_proc, "/bin/x", uav, uev, (struct ax_aspace *)&g, &entry, &sp) == errs[i] && live_allocs == base;
    }
    CHECK("exec.reader", "reader_errors_passthrough_no_leak", ok);
    CHECK("exec.reader", "relative_path_einval_passthrough", ax_exec_op_load(&the_proc, "bin/x", uav, uev, (struct ax_aspace *)&g, &entry, &sp) == -22 && live_allocs == base);
    cr_mode = 2; cr_err = -13;
    CHECK("exec.reader", "oracle_accepts_conforming_reader_on_error", reader_leaves_outputs_on_error(contract_reader, "/x"));
    cr_mode = 3;
    CHECK("exec.reader", "negative_control_oracle_flags_reader_modifying_img_on_error", !reader_leaves_outputs_on_error(contract_reader, "/x"));
    ax_free(cr_leak); cr_leak = 0;   /* the violating call above allocated; free it so the next check is exact */
    /* what the loader itself does with a violating reader: it must not crash or double free (it does not free on error) */
    cr_mode = 3; r = ax_exec_op_load(&the_proc, "/bin/x", uav, uev, (struct ax_aspace *)&g, &entry, &sp);
    CHECK("exec.reader", "violating_reader_error_passthrough_no_crash", r == -5);
    ax_free(cr_leak); cr_leak = 0;
    CHECK("exec.reader", "no_live_allocs_at_end", live_allocs == base);
    f_free(&g); ax_exec_set_file_reader(NULL);
    printf("AXV-TEST END exec.reader\n");
}

static void test_op(const char *path)
{
    size_t len; uint8_t *elf = slurp(path, &len);
    umem = calloc(1, USZ);
    printf("AXV-TEST BEGIN exec.op\n");
    struct ax_exec_result dummy; uint64_t entry = 0, sp = 0; int r;
    struct fas f = { .n = 0, .fail_map_at = -1 };
    uoff = 0; const char *av[] = { "/bin/sh", "-c", "echo hi" }, *ev[] = { "PATH=/bin", "TERM=xterm" };
    uint64_t uav = uvec(av, 3), uev = uvec(ev, 2); (void)dummy;
    CHECK("exec.op", "no_reader_enosys", ax_exec_op_load(&the_proc, "/bin/sh", uav, uev, (struct ax_aspace *)&f, &entry, &sp) == -38);
    ax_exec_set_file_reader(test_reader); reader_src = elf; reader_len = len; reader_rc = 0;
    r = ax_exec_op_load(&the_proc, "/bin/sh", uav, uev, (struct ax_aspace *)&f, &entry, &sp);
    CHECK("exec.op", "load_ok", r == 0);
    if (r == 0) {
        struct ax_elf_info in; ax_elf_parse(elf, len, &in);
        CHECK("exec.op", "entry_returned", entry == in.entry);
        const uint8_t *b = f_at(&f, sp, 8); uint64_t argc = b ? rd64(b) : 0;
        CHECK("exec.op", "argc_from_user", argc == 3);
        int ok = argc == 3;
        for (int i = 0; ok && i < 3; i++) { const uint8_t *q = f_at(&f, rd64(b + 8 + 8 * i), 1); ok = q && !strcmp((const char *)q, av[i]); }
        const uint8_t *e = b + 8 + 8 * 4; for (int i = 0; ok && i < 2; i++, e += 8) { const uint8_t *q = f_at(&f, rd64(e), 1); ok = q && !strcmp((const char *)q, ev[i]); }
        CHECK("exec.op", "argv_envp_strings_from_user", ok);
        e += 8; uint64_t fnp = 0; for (; rd64(e); e += 16) if (rd64(e) == 31) fnp = rd64(e + 8);
        const uint8_t *fn = fnp ? f_at(&f, fnp, 1) : NULL;
        CHECK("exec.op", "execfn_is_kpath", fn && !strcmp((const char *)fn, "/bin/sh"));
    }
    f_free(&f);
    struct fas g = { .n = 0, .fail_map_at = -1 };
    reader_rc = -2; CHECK("exec.op", "reader_enoent_passthrough", ax_exec_op_load(&the_proc, "/nope", uav, uev, (struct ax_aspace *)&g, &entry, &sp) == -2);
    reader_rc = 0; reader_src = (const uint8_t *)"#!/bin/sh\nthis is a script, not an ELF image.......................................\n"; reader_len = 80;
    CHECK("exec.op", "script_is_enoexec", ax_exec_op_load(&the_proc, "/x", uav, uev, (struct ax_aspace *)&g, &entry, &sp) == AX_EXEC_ENOEXEC);
    reader_src = elf; reader_len = len;
    CHECK("exec.op", "bad_argv_ptr_efault", ax_exec_op_load(&the_proc, "/x", 0xdead0000ULL, uev, (struct ax_aspace *)&g, &entry, &sp) == -14);
    CHECK("exec.op", "null_argv_einval", ax_exec_op_load(&the_proc, "/x", 0, uev, (struct ax_aspace *)&g, &entry, &sp) == AX_EXEC_EINVAL);
    uint64_t badv[2] = { 0xdead0000ULL, 0 }; uoff = (uoff + 7) & ~7u; uint64_t ubad = UBASE + uoff; memcpy(umem + uoff, badv, 16); uoff += 16;
    CHECK("exec.op", "bad_string_ptr_efault", ax_exec_op_load(&the_proc, "/x", ubad, uev, (struct ax_aspace *)&g, &entry, &sp) == -14);
    /* too many strings: 4097 pointers to one string */
    uoff = (uoff + 7) & ~7u; uint64_t one = ustr("a"); uoff = (uoff + 7) & ~7u; uint64_t many = UBASE + uoff;
    for (int i = 0; i < AX_EXEC_MAX_STRINGS + 1; i++) memcpy(umem + uoff + 8 * i, &one, 8);
    uoff += 8 * (AX_EXEC_MAX_STRINGS + 2);
    CHECK("exec.op", "too_many_args_e2big", ax_exec_op_load(&the_proc, "/x", many, uev, (struct ax_aspace *)&g, &entry, &sp) == AX_EXEC_E2BIG);
    /* one string longer than the whole budget */
    uoff = (uoff + 7) & ~7u; uint64_t lng = UBASE + uoff; memset(umem + uoff, 'q', AX_EXEC_MAX_ARGBYTES + 8); uoff += AX_EXEC_MAX_ARGBYTES + 16;
    uoff = (uoff + 7) & ~7u; uint64_t lv[2] = { lng, 0 }; uint64_t lva = UBASE + uoff; memcpy(umem + uoff, lv, 16); uoff += 16;
    CHECK("exec.op", "long_string_e2big", ax_exec_op_load(&the_proc, "/x", lva, uev, (struct ax_aspace *)&g, &entry, &sp) == AX_EXEC_E2BIG);
    f_free(&g);
    ax_exec_set_file_reader(NULL);
    uoff = 0; uint64_t cav = uvec(av, 3), cev = uvec(ev, 2);
    test_reader_contract(elf, len, cav, cev);
    free(umem); free(elf);
    printf("AXV-TEST END exec.op\n");
}

#include <sys/prctl.h>
int main(int argc, char **argv)
{
    prctl(PR_SET_DUMPABLE, 0);   /* a sanitizer abort must not make systemd-coredump entries */
    if (argc < 2) { fprintf(stderr, "usage: %s FILE.elf...\n", argv[0]); return 2; }
    for (int i = 1; i < argc; i++) test_real(argv[i]);
    size_t len; uint8_t *img = slurp(argv[1], &len);
    if (img) { test_reject(img, len); free(img); }
    test_stack_limits();
    test_synth();
    test_load_failures(argv[1]);
    test_glue(argv[1]);
    test_op(argv[1]);
    printf("# pass=%d fail=%d\n", npass, nfail);
    return nfail ? 1 : 0;
}
