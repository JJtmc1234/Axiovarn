/* SPDX-License-Identifier: MIT */
/* kmain for the exec-op QEMU test (L04-W13). run.sh copies this over kernel/core/main.c of an archive of THIS checkout and adds the
 * generated images (elfs.c, from mkelf.py). Everything below runs on the REAL paths of main:
 *   ax_exec_op_load (W13 exec glue)  <-  argv/envp read from REAL user memory of a "caller" address space that is CURRENT
 *   (ax_arch_copy_from_user via ax_syscall_boot_init, fault-safe), ELF bytes from a test file reader (a heap copy per call),
 *   loaded into a FRESH aspace from ax_aspace_new() with ax_map_alloc (W^X enforced) + ax_aspace_copy_to.
 * Checks read the new aspace back with ax_translate / ax_aspace_copy_from. The last stage enters ring 3 through
 * ax_first_user_boot with the same image and the probe (user.S) judges what it sees from ring 3; its verdict line is written
 * by the probe itself, and its exit status becomes the QEMU exit status (33 pass / 35 fail). Static-check failures end the run
 * before ring 3 with rc 35. */
#include <stdint.h>
#include <stddef.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/arch.h>
#include <ax/random_boot.h>
#include <ax/sched_boot.h>
#include <ax/syscall_boot.h>
#include <ax/first_user.h>
#include <ax/exec.h>
#include <ax/paging.h>
#include <ax/pmm.h>
#include <ax/alloc.h>

#define X(n) extern const unsigned char ax_t_elf_##n[]; extern const unsigned long ax_t_elf_##n##_len;
X(good) X(notelf) X(truncated) X(wx) X(overlap) X(kernel_half) X(past_user_hi) X(filesz_gt_memsz) X(huge_memsz_range)
X(huge_memsz_oom) X(wx_second_seg) X(no_gnu_stack) X(entry_in_bss)
#undef X

static int npass, nfail;
#define CHECK(name, cond) do { if (cond) { printk("AXV-TEST PASS exec." name "\n"); npass++; } \
	else { printk("AXV-TEST FAIL exec." name "\n"); nfail++; } } while (0)
static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static void finish(void)
{
	printk("AXV-TEST END exec pass=%d fail=%d skip=0\n", npass, nfail);
	outb(0xf4, nfail ? 0x11 : 0x10);
	for (;;) __asm__ volatile("cli; hlt");
}

/* ---- test file reader: path -> image, returns a fresh ax_alloc copy like the real reader contract ---- */
struct file { const char *path; const unsigned char *img; const unsigned long *len; };
#define F(n) { "/t/" #n, ax_t_elf_##n, &ax_t_elf_##n##_len }
static const struct file files[] = { F(good), F(notelf), F(truncated), F(wx), F(overlap), F(kernel_half), F(past_user_hi),
	F(filesz_gt_memsz), F(huge_memsz_range), F(huge_memsz_oom), F(wx_second_seg), F(no_gnu_stack), F(entry_in_bss) };
static int reader(struct ax_proc *p, const char *kpath, void **img, size_t *len)
{
	(void)p;
	for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++) {
		const char *a = files[i].path, *b = kpath;
		while (*a && *a == *b) { a++; b++; }
		if (*a || *b) continue;
		void *m = ax_alloc(*files[i].len);
		if (!m) return -12;
		for (unsigned long k = 0; k < *files[i].len; k++) ((uint8_t *)m)[k] = files[i].img[k];
		*img = m; *len = *files[i].len;
		return 0;
	}
	return -2;   /* ENOENT */
}

static uint64_t free_total(void)
{
	struct ax_pmm_stats st; uint64_t t = 0;
	ax_pmm_get_stats(&st);
	for (int i = 0; i < AX_ZONE_COUNT; i++) t += st.free_pages[i];
	return t;
}

static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int rd(struct ax_aspace *as, uint64_t va, void *dst, size_t n) { return ax_aspace_copy_from(as, dst, va, n); }
static uint64_t rd64(struct ax_aspace *as, uint64_t va) { uint64_t v = ~0ull; if (rd(as, va, &v, 8)) return ~0ull; return v; }
static int rdstr(struct ax_aspace *as, uint64_t va, char *dst, size_t max)
{
	for (size_t i = 0; i < max; i++) { if (rd(as, va + i, dst + i, 1)) return -1; if (!dst[i]) return 0; }
	return -1;
}

/* the "calling process": a user aspace holding argv/envp that ax_exec_op_load must read through the user-copy path */
#define CALLER_VA 0x500000ull
static struct ax_aspace *caller;
static uint64_t uargv, uenvp;
static int setup_caller(const char *const *argv, const char *const *envp)
{
	caller = ax_aspace_new();
	if (!caller || ax_map_alloc(caller, CALLER_VA, 4096, AX_MAP_USER | AX_MAP_WRITE)) return -1;
	uint64_t strs = CALLER_VA + 0x400, tab = CALLER_VA, n = 0;
	uint64_t av[8], ev[8]; int na = 0, ne = 0;
	for (; argv[na]; na++) { size_t l = 0; while (argv[na][l]) l++; if (ax_aspace_copy_to(caller, strs, argv[na], l + 1)) return -1; av[na] = strs; strs += l + 1; }
	for (; envp[ne]; ne++) { size_t l = 0; while (envp[ne][l]) l++; if (ax_aspace_copy_to(caller, strs, envp[ne], l + 1)) return -1; ev[ne] = strs; strs += l + 1; }
	uargv = tab;
	for (int i = 0; i < na; i++, n++) if (ax_aspace_copy_to(caller, tab + 8 * n, &av[i], 8)) return -1;
	{ uint64_t z = 0; if (ax_aspace_copy_to(caller, tab + 8 * n, &z, 8)) return -1; n++; }
	uenvp = tab + 8 * n;
	for (int i = 0; i < ne; i++, n++) if (ax_aspace_copy_to(caller, tab + 8 * n, &ev[i], 8)) return -1;
	{ uint64_t z = 0; if (ax_aspace_copy_to(caller, tab + 8 * n, &z, 8)) return -1; }
	return 0;
}

/* load /t/<n> into a fresh aspace through the real op; returns the op's rc; *out = the (half built or complete) aspace */
static int op_load(const char *path, struct ax_aspace **out, uint64_t *entry, uint64_t *sp)
{
	struct ax_aspace *as = ax_aspace_new();
	*out = as;
	if (!as) return -12345;
	return ax_exec_op_load(NULL, path, uargv, uenvp, as, entry, sp);
}

/* refusal: rc is the expected errno (0 = any negative), nothing leaked once the half-built aspace is destroyed, no panic */
static void refuse(const char *label, const char *path, int want)
{
	struct ax_aspace *as; uint64_t e = 0, s = 0;
	/* pass 1 is a warm-up: the heap keeps a page per new size class (a 98 byte image is a new class), which is caching, not a leak.
	 * Pass 2 must be exact: a real per-call leak (aspace, page tables, loader mappings) shows up there. */
	{ int r0 = op_load(path, &as, &e, &s); (void)r0; if (as) ax_aspace_destroy(as); e = s = 0; }
	uint64_t before = free_total();
	int r = op_load(path, &as, &e, &s);
	int ok = r < 0 && r != -12345 && (want == 0 || r == want) && e == 0 && s == 0;
	if (as) { ax_aspace_destroy(as); }
	uint64_t after = free_total();
	if (!ok) printk("# refuse %s: rc=%d want=%d entry=%lx sp=%lx\n", label, r, want, e, s);
	if (after != before) printk("# refuse %s: frames before=%lu after=%lu\n", label, before, after);
	printk(ok && after == before ? "AXV-TEST PASS exec.refuse_%s\n" : "AXV-TEST FAIL exec.refuse_%s\n", label);
	if (ok && after == before) npass++; else nfail++;
}

static void positive(void)
{
	static const char *const argv[] = { "/t/good", "-x", "arg two", NULL };
	static const char *const envp[] = { "PATH=/bin", "HOME=/", NULL };
	uint64_t b0 = free_total();
	struct ax_aspace *as; uint64_t entry = 0, sp = 0;
	int r = op_load("/t/good", &as, &entry, &sp);
	CHECK("load_static_elf", r == 0 && as && entry == 0x401000 && sp);
	if (r) { if (as) ax_aspace_destroy(as); return; }
	CHECK("aspace_not_active", ax_aspace_current() != as && ax_aspace_current() == caller);

	uint64_t phys; uint32_t fl; uint8_t buf[64]; int ok;
	/* text: 2 pages (headers+code), user, executable, not writable; code bytes equal the file */
	ok = 1;
	for (uint64_t va = 0x400000; va < 0x402000; va += 4096) {
		ok &= ax_translate(as, va, &phys, &fl) == 0 && (fl & AX_MAP_USER) && (fl & AX_MAP_EXEC) && !(fl & AX_MAP_WRITE);
	}
	CHECK("seg_text_rx", ok);
	ok = rd(as, 0x401000, buf, 16) == 0;
	for (int i = 0; i < 16; i++) ok &= buf[i] == ax_t_elf_good[0x1000 + i];
	CHECK("seg_text_bytes", ok);
	ok = rd(as, 0x400000, buf, 4) == 0 && buf[0] == 0x7f && buf[1] == 'E';   /* headers are mapped: AT_PHDR points here */
	CHECK("seg_headers_in_text", ok);
	/* data: 2 pages (0x403000..0x405000), user, writable, NOT executable; pattern then zeroed bss */
	ok = 1;
	for (uint64_t va = 0x403000; va < 0x405000; va += 4096)
		ok &= ax_translate(as, va, &phys, &fl) == 0 && (fl & AX_MAP_USER) && (fl & AX_MAP_WRITE) && !(fl & AX_MAP_EXEC);
	CHECK("seg_data_rw_nx", ok);
	ok = rd(as, 0x403000, buf, 0x20) == 0;
	for (int i = 0; i < 0x20; i++) ok &= buf[i] == ax_t_elf_good[0x2000 + i];
	CHECK("seg_data_bytes", ok);
	{
		uint8_t z[256]; ok = 1;
		for (uint64_t va = 0x403020; va < 0x405000; va += sizeof z) {
			size_t n = 0x405000 - va < sizeof z ? 0x405000 - va : sizeof z;
			ok &= rd(as, va, z, n) == 0;
			for (size_t i = 0; i < n; i++) ok &= z[i] == 0;
		}
		CHECK("seg_bss_zeroed", ok);
	}
	CHECK("seg_nothing_beyond", ax_translate(as, 0x405000, &phys, 0) != 0 && ax_translate(as, 0x3ff000, &phys, 0) != 0
	      && ax_translate(as, 0x402000, &phys, 0) != 0);
	/* stack */
	CHECK("stack_aligned", (sp & 15) == 0 && sp < AX_USER_STACK_TOP && sp > AX_USER_STACK_TOP - AX_USER_STACK_INITMAP);
	ok = ax_translate(as, AX_USER_STACK_TOP - 4096, &phys, &fl) == 0 && (fl & AX_MAP_USER) && (fl & AX_MAP_WRITE) && !(fl & AX_MAP_EXEC)
	  && ax_translate(as, AX_USER_STACK_TOP - AX_USER_STACK_INITMAP, &phys, 0) == 0
	  && ax_translate(as, AX_USER_STACK_TOP, &phys, 0) != 0                      /* guard: the page at the top stays unmapped */
	  && ax_translate(as, AX_USER_STACK_TOP - AX_USER_STACK_INITMAP - 4096, &phys, 0) != 0;
	CHECK("stack_mapping_rw_nx", ok);
	uint64_t argc = rd64(as, sp);
	char s[64]; ok = argc == 3;
	uint64_t a0 = rd64(as, sp + 8), a1 = rd64(as, sp + 16), a2 = rd64(as, sp + 24), an = rd64(as, sp + 32);
	ok &= rdstr(as, a0, s, sizeof s) == 0 && streq(s, argv[0]);
	ok &= rdstr(as, a1, s, sizeof s) == 0 && streq(s, argv[1]);
	ok &= rdstr(as, a2, s, sizeof s) == 0 && streq(s, argv[2]);
	ok &= an == 0 && a0 > sp && a1 > a0 && a2 > a1 && a2 < AX_USER_STACK_TOP;
	CHECK("stack_argv", ok);
	uint64_t e0 = rd64(as, sp + 40), e1 = rd64(as, sp + 48), en = rd64(as, sp + 56);
	ok = rdstr(as, e0, s, sizeof s) == 0 && streq(s, envp[0]) && rdstr(as, e1, s, sizeof s) == 0 && streq(s, envp[1]) && en == 0;
	CHECK("stack_envp", ok);
	/* auxv: pairs from sp+64 until AT_NULL */
	uint64_t aux[40][2]; int n = 0; ok = 1;
	for (uint64_t p = sp + 64; n < 40; p += 16, n++) {
		aux[n][0] = rd64(as, p); aux[n][1] = rd64(as, p + 8);
		if (aux[n][0] == 0) { n++; break; }
	}
	uint64_t at[32] = {0}; int have[32] = {0};
	for (int i = 0; i < n - 1; i++) if (aux[i][0] < 32) { at[aux[i][0]] = aux[i][1]; have[aux[i][0]] = 1; }
	ok = n >= 2 && aux[n - 1][0] == 0 && have[3] && have[4] && have[5] && have[6] && have[9] && have[25] && have[31];
	CHECK("stack_auxv_present_null_terminated", ok);
	#ifdef AX_T_NEG   /* negative control: a wrong expectation must FAIL the case and end with rc 35 */
	ok = at[6] == 8192 &&
#else
	ok = at[6] == 4096 &&
#endif
	      at[9] == 0x401000 && at[3] == 0x400040 && at[4] == 56 && at[5] == 3 && at[7] == 0 && at[23] == 0;
	CHECK("stack_auxv_values", ok);
	ok = at[31] > sp && rdstr(as, at[31], s, sizeof s) == 0 && streq(s, "/t/good")             /* AT_EXECFN = the kpath */
	  && at[25] > sp && at[25] + 16 <= AX_USER_STACK_TOP && (at[25] & 15) == 0;                 /* AT_RANDOM inside the stack, aligned */
	CHECK("stack_auxv_execfn_random", ok);
	{ uint8_t top8[8]; ok = rd(as, AX_USER_STACK_TOP - 8, top8, 8) == 0; for (int i = 0; i < 8; i++) ok &= top8[i] == 0;
	  CHECK("stack_top_zero_pad", ok); }

	/* the direct loader entry reports brk_start: page aligned end of the highest PT_LOAD (0x403000 + 0x2000) */
	struct ax_aspace *as2 = ax_aspace_new();
	struct ax_exec_args a = { argv, envp, "/t/good", {0}, 0, 0, 0, 0 };
	struct ax_exec_result res = {0};
	r = as2 ? ax_exec_load_aspace(as2, ax_t_elf_good, ax_t_elf_good_len, &a, &res) : -1;
	CHECK("brk_start_page_aligned_highest_load", r == 0 && res.brk_start == 0x405000 && (res.brk_start & 4095) == 0
	      && res.entry == entry && res.sp == sp && res.elf.nload == 2);
	if (as2) ax_aspace_destroy(as2);

	ax_aspace_destroy(as);
	CHECK("teardown_frames_back_to_baseline", free_total() == b0);
	if (free_total() != b0) printk("# teardown: baseline=%lu now=%lu\n", b0, free_total());
}

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
	random_boot_init();
	arch_init();
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());   /* real arch_copy_from_user/to_user */
	ax_sched_boot_init();                                                         /* usermode init (SYSCALL/STAR) for the ring 3 stage */
	ax_exec_set_file_reader(reader);
	printk("AXV-TEST BEGIN exec\n");

	static const char *const argv[] = { "/t/good", "-x", "arg two", NULL };
	static const char *const envp[] = { "PATH=/bin", "HOME=/", NULL };
	CHECK("caller_aspace_setup", setup_caller(argv, envp) == 0);
	if (nfail) finish();
	ax_aspace_switch(caller);   /* the caller is the CURRENT space: ax_exec_op_load reads argv/envp through ax_copy_from_user */

	/* warm-up: the first op load may leave heap pages behind (arena growth); the baselines below are exact after it */
	{ struct ax_aspace *w; uint64_t e, s; int r = op_load("/t/good", &w, &e, &s); if (w) ax_aspace_destroy(w);
	  CHECK("warmup_op_load", r == 0); }
	positive();
	{ struct ax_aspace *w; uint64_t e, s; int r = op_load("/t/nonexistent", &w, &e, &s);
	  if (w) ax_aspace_destroy(w); CHECK("reader_enoent_propagates", r == -2); }
	refuse("not_an_elf", "/t/notelf", -8);
	refuse("truncated", "/t/truncated", -8);
	refuse("wx_segment", "/t/wx", -8);
	refuse("wx_second_segment", "/t/wx_second_seg", -8);
	refuse("overlapping_loads", "/t/overlap", -8);
	refuse("kernel_half_segment", "/t/kernel_half", -8);
	refuse("past_user_hi", "/t/past_user_hi", -8);
	refuse("filesz_gt_memsz", "/t/filesz_gt_memsz", -8);
	refuse("huge_memsz_out_of_range", "/t/huge_memsz_range", -8);
	refuse("no_gnu_stack", "/t/no_gnu_stack", -8);
	refuse("entry_outside_text", "/t/entry_in_bss", -8);
	refuse("huge_memsz_oom", "/t/huge_memsz_oom", 0);   /* in range, 64 GiB: the allocator must fail with an errno, free everything on destroy */
	{ /* NULL argv is refused by the op before anything is read */
	  struct ax_aspace *w = ax_aspace_new(); uint64_t e = 0, s = 0; uint64_t b = free_total();
	  int r = ax_exec_op_load(NULL, "/t/good", 0, uenvp, w, &e, &s);
	  if (w) ax_aspace_destroy(w);
	  CHECK("refuse_null_argv", r < 0 && free_total() >= b); }
	{ /* a bad user pointer for argv: -EFAULT through the real fault-safe copy, no crash */
	  struct ax_aspace *w = ax_aspace_new(); uint64_t e = 0, s = 0;
	  int r = ax_exec_op_load(NULL, "/t/good", 0xdead0000ull, uenvp, w, &e, &s);
	  if (w) ax_aspace_destroy(w);
	  CHECK("refuse_bad_user_pointer", r == -14); }

	ax_aspace_switch(ax_aspace_kernel());
	ax_aspace_destroy(caller);
	if (nfail) finish();

	/* ring 3 stage: ax_first_user_boot with the good image; the probe prints its own verdict and ends the run (33/35) */
	printk("AXV-TEST END exec pass=%d fail=%d skip=0\n", npass, nfail);
	printk("AXV-TEST BEGIN exec_ring3\n");
	int r = ax_first_user_boot(ax_t_elf_good, ax_t_elf_good_len);
	printk("AXV-TEST FAIL exec_ring3.start rc=%d\n", r);
	printk("AXV-TEST END exec_ring3 pass=0 fail=1 skip=0\n");
	outb(0xf4, 0x11);
	for (;;) __asm__ volatile("cli; hlt");
}
