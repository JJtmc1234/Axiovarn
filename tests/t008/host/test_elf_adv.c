/* SPDX-License-Identifier: MIT */
/* Independent adversarial test of the ELF parser (ax_elf_parse). Written from docs/ELF-USERSPACE-CONTRACT.md
 * and the public header kernel/include/ax/elf.h only, without reading the author's tests.
 * Part 1: a corpus generated in memory (no files): each malformed image must be rejected with the
 *         expected code; valid variants must be accepted. Part 2: an independent oracle re-checks every
 *         ACCEPTED image against the contract. Part 3: a bounded seeded mutation fuzz (in memory, no
 *         corpus on disk, hard iteration cap). Build with ASan+UBSan; each image is a malloc'd exact-size
 *         buffer so any out-of-bounds read by the parser is caught. HOST-TESTED only. */
/* Dual mode: host (default, ASan+UBSan, malloc'd exact-size images) or in-kernel under QEMU (-DAX_QEMU, entry
 * elf_adv_main(), static buffers, printk markers). Same cases, same oracle. */
#include <ax/elf.h>
#include <stdint.h>
#ifdef AX_QEMU
#include <ax/string.h>
#include "../qemu/tq.h"
#else
#include <stdlib.h>
#include <string.h>
#include "t.h"
#endif

#define BASE 0x400000ULL
#define IMG_MAX 0x3000
#define PT_NULL 0
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_NOTE 4
#define PT_PHDR 6
#define PT_TLS 7
#define PT_GNU_EH_FRAME 0x6474e550
#define PT_GNU_STACK 0x6474e551
#define PT_GNU_RELRO 0x6474e552

struct img { uint8_t b[IMG_MAX]; size_t len; };
static void w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void w64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

/* Program header slot i is at 64 + 56*i. Fields: type(4) flags(4) off(8) vaddr(8) paddr(8) filesz(8) memsz(8) align(8) */
static uint8_t *ph(struct img *m, int i) { return m->b + 64 + 56 * i; }
static void setph(struct img *m, int i, uint32_t type, uint32_t fl, uint64_t off, uint64_t va, uint64_t fsz, uint64_t msz, uint64_t al)
{
	uint8_t *p = ph(m, i);
	w32(p, type); w32(p + 4, fl); w64(p + 8, off); w64(p + 16, va); w64(p + 24, va); w64(p + 32, fsz); w64(p + 40, msz); w64(p + 48, al);
}
static void setphnum(struct img *m, int n) { w16(m->b + 56, (uint16_t)n); }

/* Base: ELF header + 4 phdrs. [0] RX load of the first 0x1000 bytes (headers + code) at BASE,
 * [1] RW load at file 0x1000 -> BASE+0x1000 with bss, [2] GNU_STACK RW, [3] NOTE. entry = BASE+0x100. */
static void base(struct img *m)
{
	memset(m, 0, sizeof *m);
	m->len = 0x2000;
	uint8_t *e = m->b;
	memcpy(e, "\177ELF", 4);
	e[4] = 2; e[5] = 1; e[6] = 1; e[7] = 0;
	w16(e + 16, 2); w16(e + 18, 62); w32(e + 20, 1);
	w64(e + 24, BASE + 0x100);   /* entry */
	w64(e + 32, 64);             /* phoff */
	w16(e + 52, 64); w16(e + 54, 56); w16(e + 56, 4);
	setph(m, 0, PT_LOAD, 5, 0, BASE, 0x1000, 0x1000, 0x1000);
	setph(m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x3000, 0x1000);
	setph(m, 2, PT_GNU_STACK, 6, 0, 0, 0, 0, 16);
	setph(m, 3, PT_NOTE, 4, 0x200, BASE + 0x200, 0x20, 0x20, 4);
}

static int parse(const struct img *m, size_t len, struct ax_elf_info *o)
{
#ifdef AX_QEMU
	static uint8_t exact[IMG_MAX];   /* no ASan in the kernel; the parser's own bounds are what is under test */
	memcpy(exact, m->b, len);
	memset(o, 0xA5, sizeof *o);
	return ax_elf_parse(exact, len, o);
#else
	void *exact = malloc(len ? len : 1);   /* exact-size heap copy so ASan sees any OOB read */
	if (!exact) abort();
	memcpy(exact, m->b, len);
	memset(o, 0xA5, sizeof *o);
	int r = ax_elf_parse(exact, len, o);
	free(exact);
	return r;
#endif
}

/* ---- independent oracle: what an ACCEPTED image must satisfy per the contract ---- */
static const char *oracle(const struct ax_elf_info *o, const uint8_t *img, size_t len)
{
	if (o->nload < 1 || o->nload > AX_ELF_MAX_LOAD) return "nload range";
	int entry_ok = 0;
	for (uint32_t i = 0; i < o->nload; i++) {
		const struct ax_elf_seg *s = &o->load[i];
		if (s->filesz > s->memsz) return "filesz>memsz";
		if (s->off > len || s->filesz > len - s->off) return "file range outside image";
		if (s->vaddr < 0x10000ULL) return "below 0x10000";
		if (s->vaddr > AX_ELF_USER_HI || s->memsz > AX_ELF_USER_HI - s->vaddr) return "above user hi (incl. stack reserve) / wrap";
		if ((s->flags & 2) && (s->flags & 1)) return "W^X";
		if ((s->off & 0xfff) != (s->vaddr & 0xfff)) return "off/vaddr not congruent";
		if ((s->flags & 1) && o->entry >= s->vaddr && o->entry - s->vaddr < s->filesz) entry_ok = 1; /* CHANGED (W13 4f36d54): file-backed part only */
		for (uint32_t j = i + 1; j < o->nload; j++) {
			const struct ax_elf_seg *t = &o->load[j];
			uint64_t a0 = s->vaddr & ~0xfffULL, a1 = (s->vaddr + s->memsz + 0xfff) & ~0xfffULL;
			uint64_t b0 = t->vaddr & ~0xfffULL, b1 = (t->vaddr + t->memsz + 0xfff) & ~0xfffULL;
			if (a0 < b1 && b0 < a1) return "page overlap";
		}
	}
	if (!entry_ok) return "entry not in file-backed part of an X load";
	if (o->has_tls && o->tls_filesz) {   /* NEW contract rule: TLS init image inside one load's file-backed range */
		int in = 0;
		for (uint32_t i = 0; i < o->nload; i++) { const struct ax_elf_seg *s = &o->load[i];
			if (o->tls_vaddr >= s->vaddr && o->tls_filesz <= s->filesz && o->tls_vaddr - s->vaddr <= s->filesz - o->tls_filesz) in = 1; }
		if (!in) return "TLS init image not inside a load";
	}
	uint64_t phoff; memcpy(&phoff, img + 32, 8);
	int vis = 0;
	for (uint32_t i = 0; i < o->nload; i++) {
		const struct ax_elf_seg *s = &o->load[i];
		if (phoff >= s->off && phoff + (uint64_t)o->phnum * o->phent <= s->off + s->filesz &&
		    o->phdr_vaddr == s->vaddr + (phoff - s->off)) vis = 1;
	}
	if (!vis) return "AT_PHDR not inside a load";
	if (o->phent != 56) return "phent";
	uint64_t hi = 0;
	for (uint32_t i = 0; i < o->nload; i++) { uint64_t e = o->load[i].vaddr + o->load[i].memsz; if (e > hi) hi = e; }
	if (o->brk_start != ((hi + 0xfff) & ~0xfffULL)) return "brk_start != page-aligned end of highest load";
	return 0;
}

/* One expectation: code `want` (exact) or, if want==ANY_REJECT, any negative code. */
#define ANY_REJECT 1
static void expect(const char *name, const struct img *m, size_t len, int want)
{
	struct ax_elf_info o;
	int r = parse(m, len, &o);
	if (want == ANY_REJECT) {
		if (r < 0) { T_CHECK(name, 1); }
		else { t_fail++; printf("AXV-TEST FAIL %s.%s accepted, expected a rejection\n", t_suite, name); }
		return;
	}
	if (r == want) { T_CHECK(name, 1); }
	else { t_fail++; printf("AXV-TEST FAIL %s.%s got %d (%s), expected %d (%s)\n", t_suite, name, r, ax_elf_strerror(r), want, ax_elf_strerror(want)); }
}
#define EXP_OK(name, m) do { struct ax_elf_info o_; int r_ = parse(&(m), (m).len, &o_); \
	const char *w_ = r_ == 0 ? oracle(&o_, (m).b, (m).len) : "rejected"; \
	if (r_ == 0 && !w_) { T_CHECK(name, 1); } else { t_fail++; printf("AXV-TEST FAIL %s.%s r=%d %s\n", t_suite, name, r_, w_ ? w_ : ""); } } while (0)

static uint64_t rng = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int elf_adv_main(long fuzz_iters)
{
	if (fuzz_iters > 5000000) fuzz_iters = 5000000;   /* hard cap, memory use is constant anyway */
	t_begin("elf_adv");
	static struct img m; struct ax_elf_info o;   /* static: keeps the kernel stack small */

	/* ---- valid baseline and acceptable variants ---- */
	base(&m);
	{ int r = parse(&m, m.len, &o);
	  T_CHECK("valid_base_accepted", r == 0);
	  T_CHECK("valid_base_entry", r == 0 && o.entry == BASE + 0x100);
	  T_CHECK("valid_base_phdr_vaddr", r == 0 && o.phdr_vaddr == BASE + 64 && o.phnum == 4 && o.phent == 56);
	  T_CHECK("valid_base_nload_2", r == 0 && o.nload == 2);
	  T_CHECK("valid_base_brk", r == 0 && o.brk_start == BASE + 0x4000);
	  T_CHECK("valid_base_oracle", r == 0 && oracle(&o, m.b, m.len) == 0); }
	base(&m); m.b[7] = 3;                           EXP_OK("accept_osabi_gnu", m);
	base(&m); setph(&m, 3, PT_GNU_RELRO, 4, 0x1000, BASE + 0x1000, 0x100, 0x100, 1); EXP_OK("accept_relro", m);
	base(&m); setph(&m, 3, PT_GNU_EH_FRAME, 4, 0x300, BASE + 0x300, 8, 8, 4); EXP_OK("accept_eh_frame", m);
	base(&m); setph(&m, 3, 0x70000001, 4, 0, 0, 0, 0, 0); EXP_OK("accept_unknown_ptype_ignored", m);
	base(&m); setph(&m, 3, PT_NULL, 0, 0, 0, 0, 0, 0); EXP_OK("accept_pt_null", m);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x10, 0x40, 8); EXP_OK("accept_one_tls", m);
	base(&m); setph(&m, 3, PT_PHDR, 4, 64, BASE + 64, 4 * 56, 4 * 56, 8); EXP_OK("accept_pt_phdr", m);
	/* loads listed in descending address order (contract: sorted is NOT required) */
	base(&m); { uint8_t t[56]; memcpy(t, ph(&m, 0), 56); memcpy(ph(&m, 0), ph(&m, 1), 56); memcpy(ph(&m, 1), t, 56); } EXP_OK("accept_unsorted_loads", m);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x800, 0x1000); EXP_OK("accept_no_bss", m);

	/* ---- header rejections ---- */
	base(&m); expect("rej_empty", &m, 0, AX_ELF_E_TRUNC);
	base(&m); expect("rej_len1", &m, 1, AX_ELF_E_TRUNC);
	base(&m); expect("rej_len3", &m, 3, AX_ELF_E_TRUNC);
	base(&m); expect("rej_len63", &m, 63, AX_ELF_E_TRUNC);
	base(&m); expect("rej_len64_phdrs_cut", &m, 64, ANY_REJECT);
	base(&m); expect("rej_phdr_table_half_cut", &m, 64 + 56 * 3 + 10, ANY_REJECT);
	base(&m); m.b[0] = 0; expect("rej_magic", &m, m.len, AX_ELF_E_MAGIC);
	base(&m); m.b[3] = 'G'; expect("rej_magic_last_byte", &m, m.len, AX_ELF_E_MAGIC);
	base(&m); m.b[4] = 1; expect("rej_class32", &m, m.len, AX_ELF_E_CLASS);
	base(&m); m.b[4] = 0; expect("rej_class0", &m, m.len, AX_ELF_E_CLASS);
	base(&m); m.b[5] = 2; expect("rej_big_endian", &m, m.len, AX_ELF_E_CLASS);
	base(&m); m.b[5] = 0; expect("rej_endian0", &m, m.len, AX_ELF_E_CLASS);
	base(&m); m.b[6] = 2; expect("rej_ident_version", &m, m.len, ANY_REJECT);
	base(&m); w32(m.b + 20, 2); expect("rej_e_version", &m, m.len, ANY_REJECT);
	base(&m); w16(m.b + 18, 3); expect("rej_machine_i386", &m, m.len, AX_ELF_E_MACHINE);
	base(&m); w16(m.b + 18, 183); expect("rej_machine_aarch64", &m, m.len, AX_ELF_E_MACHINE);
	base(&m); w16(m.b + 18, 0); expect("rej_machine_none", &m, m.len, AX_ELF_E_MACHINE);
	base(&m); w16(m.b + 16, 3); expect("rej_et_dyn", &m, m.len, AX_ELF_E_TYPE);
	base(&m); w16(m.b + 16, 1); expect("rej_et_rel", &m, m.len, AX_ELF_E_TYPE);
	base(&m); w16(m.b + 16, 4); expect("rej_et_core", &m, m.len, AX_ELF_E_TYPE);
	base(&m); w16(m.b + 16, 0); expect("rej_et_none", &m, m.len, AX_ELF_E_TYPE);
	base(&m); m.b[7] = 97; expect("rej_osabi_arm", &m, m.len, AX_ELF_E_OSABI);
	base(&m); m.b[7] = 9; expect("rej_osabi_freebsd", &m, m.len, AX_ELF_E_OSABI);
	base(&m); w16(m.b + 54, 32); expect("rej_phentsize_32", &m, m.len, AX_ELF_E_PHDR);
	base(&m); w16(m.b + 54, 0); expect("rej_phentsize_0", &m, m.len, AX_ELF_E_PHDR);
	base(&m); w16(m.b + 54, 57); expect("rej_phentsize_57", &m, m.len, ANY_REJECT);
	base(&m); setphnum(&m, 0); expect("rej_phnum_0", &m, m.len, ANY_REJECT);
	base(&m); setphnum(&m, 0xFFFF); expect("rej_phnum_ffff_overflow", &m, m.len, ANY_REJECT);
	base(&m); setphnum(&m, 0x8000); expect("rej_phnum_8000", &m, m.len, ANY_REJECT);
	base(&m); setphnum(&m, 200); expect("rej_phnum_past_image", &m, 0x400, ANY_REJECT);
	base(&m); w64(m.b + 32, 0xFFFFFFFFFFFFFFF0ULL); expect("rej_phoff_wrap", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 32, m.len); expect("rej_phoff_at_end", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 32, m.len - 8); expect("rej_phoff_straddles_end", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 32, 0x8000000000000000ULL); expect("rej_phoff_huge", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 32, 3); expect("rej_phoff_unaligned_garbage_headers", &m, m.len, ANY_REJECT);

	/* ---- segment rejections ---- */
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x900, 0x800, 0x1000); expect("rej_filesz_gt_memsz", &m, m.len, AX_ELF_E_SEGSIZE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x1001, 0x1001, 0x1000); expect("rej_file_range_past_image", &m, m.len, AX_ELF_E_SEGSIZE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0xFFFFFFFFFFFFF000ULL, BASE + 0x1000 + 0, 0x2000, 0x2000, 0x1000); expect("rej_off_plus_filesz_wraps", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0xFFFFFFFFFFFFF000ULL, 0xFFFFFFFFFFFFF000ULL, 0x1000); expect("rej_filesz_huge", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0xFFFFFFFFFFFFF000ULL, 0x100, 0x2000, 0x1000); expect("rej_vaddr_plus_memsz_wraps", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0xFFFF800000001000ULL, 0x100, 0x100, 0x1000); expect("rej_vaddr_kernel_half", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0xFFFFFFFF80001000ULL, 0x100, 0x100, 0x1000); expect("rej_vaddr_higher_half_kernel", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0x00007ffffffff000ULL, 0x100, 0x100, 0x1000); expect("rej_vaddr_at_user_hi", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0x00007fffffffe000ULL, 0x100, 0x2000, 0x1000); expect("rej_segment_crosses_user_hi", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0x8000, 0x100, 0x100, 0x1000); expect("rej_vaddr_below_0x10000", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0, 0x100, 0x100, 0x1000); expect("rej_vaddr_zero", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x100, 1ULL << 47, 0x1000); expect("rej_memsz_huge_2^47", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x100, 0xFFFFFFFFFFFFFFFFULL, 0x1000); expect("rej_memsz_max", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x800, 0x800, 0x800, 0x1000); expect("rej_load_overlaps_previous_page", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x800, 0x1000);
	          setph(&m, 3, PT_LOAD, 4, 0x1800, BASE + 0x1800, 0x100, 0x100, 0x1000); expect("rej_two_loads_share_a_page", &m, m.len, AX_ELF_E_OVERLAP);
	base(&m); setph(&m, 3, PT_LOAD, 5, 0, BASE, 0x1000, 0x1000, 0x1000); expect("rej_identical_loads_overlap", &m, m.len, AX_ELF_E_OVERLAP);
	base(&m); setph(&m, 1, PT_LOAD, 7, 0x1000, BASE + 0x1000, 0x800, 0x800, 0x1000); expect("rej_rwx_load", &m, m.len, AX_ELF_E_WX);
	base(&m); setph(&m, 0, PT_LOAD, 7, 0, BASE, 0x1000, 0x1000, 0x1000); expect("rej_rwx_code_load", &m, m.len, AX_ELF_E_WX);
	base(&m); setph(&m, 3, PT_INTERP, 4, 0x200, BASE + 0x200, 0x10, 0x10, 1); expect("rej_pt_interp", &m, m.len, AX_ELF_E_DYNAMIC);
	base(&m); setph(&m, 3, PT_DYNAMIC, 6, 0x1000, BASE + 0x1000, 0x10, 0x10, 8); expect("rej_pt_dynamic", &m, m.len, AX_ELF_E_DYNAMIC);
	base(&m); w64(m.b + 24, BASE + 0x1100); expect("rej_entry_in_nonexec_load", &m, m.len, AX_ELF_E_ENTRY);
	base(&m); w64(m.b + 24, 0x1000); expect("rej_entry_below_user", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 24, BASE + 0x2000); expect("rej_entry_in_gap", &m, m.len, AX_ELF_E_ENTRY);
	base(&m); w64(m.b + 24, 0); expect("rej_entry_zero", &m, m.len, AX_ELF_E_ENTRY);
	base(&m); w64(m.b + 24, 0xFFFFFFFFFFFFFFFFULL); expect("rej_entry_max", &m, m.len, ANY_REJECT);
	base(&m); w64(m.b + 24, BASE + 0x1000); expect("rej_entry_one_past_exec_seg_end", &m, m.len, AX_ELF_E_ENTRY);
	base(&m); setph(&m, 2, PT_NULL, 0, 0, 0, 0, 0, 0); expect("rej_no_gnu_stack", &m, m.len, AX_ELF_E_STACK);
	base(&m); setph(&m, 2, PT_GNU_STACK, 7, 0, 0, 0, 0, 16); expect("rej_gnu_stack_exec", &m, m.len, AX_ELF_E_STACK);
	base(&m); setph(&m, 2, PT_GNU_STACK, 1, 0, 0, 0, 0, 16); expect("rej_gnu_stack_x_only", &m, m.len, AX_ELF_E_STACK);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x10, 0x40, 8);
	          setphnum(&m, 5); setph(&m, 4, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x10, 0x40, 8); expect("rej_two_pt_tls", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x10, 0x40, 8192); expect("rej_tls_align_over_page", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x3000, 0x1800); expect("rej_align_not_pow2", &m, m.len, AX_ELF_E_ALIGN);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x3000, 0x100); expect("rej_align_below_page", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x3000, 3); expect("rej_align_3", &m, m.len, ANY_REJECT);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1040, 0x100, 0x100, 0x1000); expect("rej_offset_vaddr_incongruent", &m, m.len, AX_ELF_E_ALIGN);
	base(&m); setph(&m, 0, PT_NULL, 0, 0, 0, 0, 0, 0); setph(&m, 1, PT_NULL, 0, 0, 0, 0, 0, 0); expect("rej_no_pt_load", &m, m.len, AX_ELF_E_NOLOAD);
	base(&m); setph(&m, 0, PT_LOAD, 5, 0x1000, BASE + 0x1000 - 0x1000, 0x100, 0x100, 0x1000); /* headers now outside any load? phdr at off 64 is below off 0x1000 */
	          setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1000, 0x800, 0x800, 0x1000); expect("rej_phdr_table_not_in_any_load", &m, m.len, ANY_REJECT);
	/* 17 PT_LOADs (above AX_ELF_MAX_LOAD) laid out on distinct pages: must reject, never overflow load[] */
	base(&m); setphnum(&m, 19);
	for (int i = 0; i < 19; i++) setph(&m, i, PT_LOAD, 4, 0x1000, BASE + 0x100000 * (uint64_t)(i + 1) + 0x1000, 0x10, 0x10, 0x1000);
	expect("rej_too_many_loads_no_overflow", &m, m.len, ANY_REJECT);

	/* align=1 means "no alignment" in ELF, but a loader that maps whole pages still needs off == va (mod 4096) */
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, BASE + 0x1040, 0x100, 0x100, 1); expect("rej_align1_offset_vaddr_incongruent", &m, m.len, AX_ELF_E_ALIGN);
	/* CHANGED EXPECTATION (contract rev 4f36d54): e_phnum <= 128 is scanned, harmless extras ignored. Before: rejected with PHDR. */
	base(&m); setphnum(&m, 17); for (int i = 3; i < 17; i++) setph(&m, i, PT_NOTE, 4, 0x200, BASE + 0x200, 0x20, 0x20, 4);
	EXP_OK("accept_17_phdrs_extra_notes_ignored", m);
	base(&m); setphnum(&m, 60); for (int i = 3; i < 60; i++) setph(&m, i, PT_NOTE, 4, 0x200, BASE + 0x200, 0x20, 0x20, 4);
	m.len = 0x2000; EXP_OK("accept_60_phdrs", m);
	{ struct ax_elf_info o3; int r3 = parse(&m, m.len, &o3); T_CHECK("accept_60_phdrs_reports_real_phnum", r3 == 0 && o3.phnum == 60); }
	base(&m); setphnum(&m, 129); for (int i = 3; i < 129; i++) setph(&m, i, PT_NOTE, 4, 0x200, BASE + 0x200, 0x20, 0x20, 4);
	expect("rej_129_phdrs", &m, m.len, AX_ELF_E_PHDR);
	base(&m); setphnum(&m, 1000); expect("rej_1000_phdrs", &m, m.len, ANY_REJECT);
	/* the 16-PT_LOAD cap still holds: 17 loads (+ stack) must be rejected without overflowing load[] */
	/* image is otherwise fully valid (entry + phdrs in load 0): only the 17th PT_LOAD is wrong */
	base(&m); setphnum(&m, 18);
	setph(&m, 0, PT_LOAD, 5, 0, BASE, 0x1000, 0x1000, 0x1000);
	for (int i = 1; i < 17; i++) setph(&m, i, PT_LOAD, 6, 0x1000, BASE + 0x100000 * (uint64_t)i + 0x1000, 0x10, 0x10, 0x1000);
	setph(&m, 17, PT_GNU_STACK, 6, 0, 0, 0, 0, 16); expect("rej_17_pt_loads_otherwise_valid", &m, m.len, AX_ELF_E_PHDR);
	base(&m); setphnum(&m, 17);
	setph(&m, 0, PT_LOAD, 5, 0, BASE, 0x1000, 0x1000, 0x1000);
	for (int i = 1; i < 16; i++) setph(&m, i, PT_LOAD, 6, 0x1000, BASE + 0x100000 * (uint64_t)i + 0x1000, 0x10, 0x10, 0x1000);
	setph(&m, 16, PT_GNU_STACK, 6, 0, 0, 0, 0, 16); EXP_OK("accept_exactly_16_pt_loads", m);
	/* NEW: segment inside the 8 MiB stack reserve below the old top is now a RANGE error */
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, 0x00007fffff800000ULL, 0x100, 0x100, 0x1000); expect("rej_segment_in_stack_reserve", &m, m.len, AX_ELF_E_RANGE);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, AX_ELF_USER_HI - 0x1000, 0x100, 0x1000, 0x1000); EXP_OK("accept_segment_ending_exactly_at_user_hi", m);
	base(&m); setph(&m, 1, PT_LOAD, 6, 0x1000, AX_ELF_USER_HI - 0x1000, 0x100, 0x1001, 0x1000); expect("rej_segment_one_byte_past_user_hi", &m, m.len, AX_ELF_E_RANGE);
	/* NEW: PT_TLS init image must lie in the file-backed part of one PT_LOAD */
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x900, 0x900, 8); expect("rej_tls_image_beyond_load_filesz", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x20000, 0x10, 0x10, 8); expect("rej_tls_image_in_no_load", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000 + 0x7f8, 0x10, 0x10, 8); expect("rej_tls_image_straddles_load_filesz_end", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000 + 0x7f0, 0x10, 0x10, 8); EXP_OK("accept_tls_image_ending_exactly_at_filesz_end", m);
	base(&m); setph(&m, 3, PT_TLS, 4, 0, 0, 0, 0x40, 8); EXP_OK("accept_tls_filesz0_bss_only", m);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, 0xFFFFFFFFFFFFFFF0ULL, 0x20, 0x20, 8); expect("rej_tls_vaddr_plus_filesz_wraps", &m, m.len, AX_ELF_E_TLS);
	base(&m); setph(&m, 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 8); expect("rej_tls_filesz_max", &m, m.len, ANY_REJECT);
	/* CHANGED EXPECTATION (contract rev 4f36d54): entry in the zero-filled tail of an X load is now ENTRY. Before: accepted. */
	base(&m); setph(&m, 0, PT_LOAD, 5, 0, BASE, 0x800, 0x1000, 0x1000); w64(m.b + 24, BASE + 0x900); expect("rej_entry_in_xseg_bss_tail", &m, m.len, AX_ELF_E_ENTRY);
	base(&m); setph(&m, 0, PT_LOAD, 5, 0, BASE, 0x800, 0x1000, 0x1000); w64(m.b + 24, BASE + 0x7ff); EXP_OK("accept_entry_last_file_backed_byte", m);
	base(&m); setph(&m, 0, PT_LOAD, 5, 0, BASE, 0x800, 0x1000, 0x1000); w64(m.b + 24, BASE + 0x800); expect("rej_entry_first_bss_byte", &m, m.len, AX_ELF_E_ENTRY);

	/* ---- fuzz: seeded mutation of the baseline and of accepted variants; oracle on every accept ---- */
	long accepted = 0, rejected = 0, oracle_bad = 0, crashes_expected_by_asan = 0;
	(void)crashes_expected_by_asan;
	static struct img seeds[4]; base(&seeds[0]); base(&seeds[1]); setph(&seeds[1], 3, PT_TLS, 4, 0x1000, BASE + 0x1000, 0x10, 0x40, 8);
	base(&seeds[2]); seeds[2].b[7] = 3; base(&seeds[3]); setph(&seeds[3], 3, PT_GNU_RELRO, 4, 0x1000, BASE + 0x1000, 0x100, 0x100, 1);
	for (long it = 0; it < fuzz_iters; it++) {
		static struct img f; f = seeds[rnd() & 3];
		unsigned nmut = 1 + (unsigned)(rnd() % 4);
		for (unsigned k = 0; k < nmut; k++) {
			uint64_t r = rnd();
			size_t pos = (r >> 8) % (64 + 56 * 6);          /* hit the ELF and program headers mostly */
			switch (r & 3) {
			case 0: f.b[pos] ^= (uint8_t)(1u << ((r >> 40) & 7)); break;
			case 1: f.b[pos] = (uint8_t)(r >> 32); break;
			case 2: { static const uint64_t iv[] = { 0, 1, 0xFFF, 0x1000, 0xFFFFFFFFULL, 0x7fffffffffffULL, 0x800000000000ULL, 0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL };
			          uint64_t v = iv[(r >> 20) % 9]; size_t p8 = pos & ~7ULL; memcpy(f.b + p8, &v, 8); break; }
			default: { size_t p2 = pos & ~1ULL; uint16_t v = (uint16_t)(r >> 24); memcpy(f.b + p2, &v, 2); }
			}
		}
		size_t len = (rnd() % 8 == 0) ? (size_t)(rnd() % (f.len + 1)) : f.len;   /* sometimes truncate */
		int r = parse(&f, len, &o);
		if (r == 0) { accepted++; const char *w = oracle(&o, f.b, len); if (w) { if (++oracle_bad <= 5) printf("# oracle violation on accepted image (iter %ld): %s\n", it, w); } }
		else rejected++;
	}
	printf("# fuzz iters=%ld accepted=%ld rejected=%ld oracle_violations=%ld\n", fuzz_iters, accepted, rejected, oracle_bad);
	T_CHECK("fuzz_no_oracle_violations", oracle_bad == 0);
	T_CHECK("fuzz_exercised_both_outcomes", accepted > 0 && rejected > 0);
	return t_end();
}

#ifndef AX_QEMU
int main(int argc, char **argv) { return elf_adv_main(argc > 1 ? atol(argv[1]) : 200000); }
#endif
