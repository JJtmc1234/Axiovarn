/* SPDX-License-Identifier: MIT */
/* Hostile-archive test for ax_mini_cpio_find (kernel/core/mini_cpio.c), written independently of the reader (L05-W15).
 * Every archive lives in an EXACT-size malloc so ASan flags a 1-byte over-read. Host only. Run via run.sh, which links
 * tests/common/ax_nodump.c: this binary REFUSES to run (exit 70) if PR_GET_DUMPABLE != 0, so a sanitizer abort can never
 * leave a core dump / desktop popup. Prints AXV-TEST PASS/FAIL lines and a final "# cases=N fails=M". */
#include <sys/prctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ax/mini_cpio.h>

static int fails, cases;
static long flips;   /* byte-flip mutations executed (reported separately: run.sh requires the exact number) */

static void nullchk(const char *label, int r)
{
	cases++;
	if (r != -22) { fails++; printf("AXV-TEST FAIL hostile.%s r=%d (want -22)\n", label, r); }
	else printf("AXV-TEST PASS hostile.%s\n", label);
}

static size_t put_ent(unsigned char *o, size_t off, const char *name, uint32_t mode, uint32_t fsize, const void *data, int nsize_override)
{
	char h[111];
	uint32_t nsize = nsize_override >= 0 ? (uint32_t)nsize_override : (uint32_t)strlen(name) + 1;
	snprintf(h, sizeof h, "070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X", 1u, mode, 0u, 0u, 1u, 0u, fsize, 0u, 0u, 0u, 0u, nsize, 0u);
	memcpy(o + off, h, 110); off += 110;
	size_t nl = strlen(name) + 1; memcpy(o + off, name, nl); off += nl;
	while (off & 3) o[off++] = 0;
	if (data) memcpy(o + off, data, fsize); else memset(o + off, 0xAB, fsize);
	off += fsize;
	while (off & 3) o[off++] = 0;
	return off;
}

/* run on an exact-size copy of buf[0..len). want_any=1 cases check MEMORY SAFETY and the result contract only (any of 0/-2/-21/-22, hit inside the
 * buffer, outputs untouched on error), not a specific result: they probe corrupt input where several outcomes are legitimate. */
static void run(const char *label, const unsigned char *buf, size_t len, const char *path, int want_any /* 1: any of {0,-2,-21,-22} */, int want)
{
	unsigned char *c = malloc(len ? len : 1);
	memcpy(c, buf, len);
	const void *d = (void *)0x1; size_t sz = 77;
	int r = ax_mini_cpio_find(c, len, path, &d, &sz);
	int ok = (r == 0 || r == -2 || r == -21 || r == -22);
	if (r == 0 && !((const unsigned char *)d >= c && (const unsigned char *)d + sz <= c + len)) ok = 0;
	if (r != 0 && (d != (void *)0x1 || sz != 77)) ok = 0;   /* header promises untouched outputs on error */
	if (!want_any && r != want) ok = 0;
	cases++;
	if (!ok) { fails++; printf("AXV-TEST FAIL hostile.%s r=%d (want %d)\n", label, r, want_any ? 99 : want); }
	else printf("AXV-TEST PASS hostile.%s r=%d\n", label, r);
	free(c);
}

int main(void)
{
	if (prctl(PR_GET_DUMPABLE) != 0) { puts("AXV-TEST FAIL hostile.not_non_dumpable (link tests/common/ax_nodump.c)"); return 70; }
	unsigned char a[4096];
	size_t n;

	/* baseline valid */
	n = put_ent(a, 0, "init", 0100755, 5, "hello", -1); size_t nv = n; n = put_ent(a, n, "TRAILER!!!", 0, 0, 0, -1);
	run("valid_find", a, n, "init", 0, 0);
	run("valid_find_slash", a, n, "/init", 0, 0);
	run("valid_missing", a, n, "nope", 0, -2);
	run("null_len0", a, 0, "init", 0, -22);
	run("len_109", a, 109, "init", 0, -22);
	run("len_110_only_hdr", a, 110, "init", 1, 0);
	run("empty_path", a, n, "", 0, -22);
	run("slash_path", a, n, "/", 0, -22);
	/* every prefix of the valid archive (truncation everywhere) */
	for (size_t l = 0; l <= n; l++) { char lb[48]; snprintf(lb, sizeof lb, "prefix_%zu", l); run(lb, a, l, "init", 1, 0); }
	/* missing trailer: valid entry then exactly at end */
	run("no_trailer", a, nv, "nope", 0, -22);
	run("no_trailer_find_ok", a, nv, "init", 0, 0);

	unsigned char b[4096];
	/* filesize 0xFFFFFFFF */
	n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); memcpy(b + 6 + 8 * 6, "FFFFFFFF", 8); run("filesize_ffffffff", b, n, "init", 0, -22);
	/* filesize past end by 1 */
	/* fsize past the end of the buffer: entry says 5 data bytes, header(110)+name(5, padded to 116) -> data needs [116,121) */
	n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); run("filesize_past_end_by_4", b, 117, "init", 0, -22); run("filesize_past_end_by_1", b, 120, "init", 0, -22); run("filesize_exact_end", b, 121, "init", 0, 0);
	/* namesize 0xFFFFFFFF, 0, huge-but-wrapping */
	n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); memcpy(b + 6 + 8 * 11, "FFFFFFFF", 8); run("namesize_ffffffff", b, n, "init", 0, -22);
	memcpy(b + 6 + 8 * 11, "00000000", 8); run("namesize_0", b, n, "init", 0, -22);
	memcpy(b + 6 + 8 * 11, "00000100", 8); run("namesize_256_past_end", b, n, "init", 0, -22);
	/* name without NUL: namesize 4 for "init" (NUL at index 4 is outside nsize) */
	n = put_ent(b, 0, "init", 0100755, 5, "hello", 4); run("name_without_nul", b, n, "init", 0, -22);
	/* non-hex digits in each of the three used fields and in an unused one */
	for (int f = 0; f < 13; f++) { n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); b[6 + 8 * f + 3] = 'g'; char lb[32]; snprintf(lb, sizeof lb, "nonhex_field_%d", f); run(lb, b, n, "init", 1, 0); }
	/* bad magic / CRC magic */
	n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); b[5] = '2'; run("magic_070702", b, n, "init", 0, -22);
	b[0] = 0; run("magic_zero", b, n, "init", 0, -22);
	/* odd alignment: names of length 0..9 so name_off+nsize hits every residue mod 4, then find the second file */
	for (int nl = 1; nl <= 9; nl++) {
		char nm[16]; memset(nm, 'x', nl); nm[nl] = 0; size_t m = put_ent(b, 0, nm, 0100644, nl, 0, -1); m = put_ent(b, m, "init", 0100755, 3, "abc", -1); m = put_ent(b, m, "TRAILER!!!", 0, 0, 0, -1);
		char lb[32]; snprintf(lb, sizeof lb, "align_namelen_%d", nl); run(lb, b, m, "init", 0, 0);
	}
	/* names that are near-trailers: must not be treated as the trailer */
	n = put_ent(b, 0, "TRAILER!!!x", 0100644, 0, 0, -1); n = put_ent(b, n, "init", 0100755, 1, "z", -1); n = put_ent(b, n, "TRAILER!!!", 0, 0, 0, -1); run("near_trailer_longer", b, n, "init", 0, 0);
	n = put_ent(b, 0, "TRAILER!!", 0100644, 0, 0, -1); n = put_ent(b, n, "init", 0100755, 1, "z", -1); n = put_ent(b, n, "TRAILER!!!", 0, 0, 0, -1); run("near_trailer_shorter", b, n, "init", 0, 0);
	/* trailer name with nsize 10 (no NUL inside) at the very end of buffer */
	n = put_ent(b, 0, "TRAILER!!!", 0, 0, 0, 10); run("trailer_nsize10_no_nul", b, n - 0, "init", 1, 0);
	{ size_t t = 110 + 10; run("trailer_nsize10_exact_end", b, t, "init", 1, 0); }
	/* entries after the trailer are ignored */
	n = put_ent(b, 0, "TRAILER!!!", 0, 0, 0, -1); n = put_ent(b, n, "init", 0100755, 1, "z", -1); run("after_trailer_ignored", b, n, "init", 0, -2);
	/* directory entry named init */
	n = put_ent(b, 0, "init", 0040755, 0, 0, -1); n = put_ent(b, n, "TRAILER!!!", 0, 0, 0, -1); run("dir_named_init", b, n, "init", 0, -21);
	/* zero-length file */
	n = put_ent(b, 0, "init", 0100755, 0, 0, -1); n = put_ent(b, n, "TRAILER!!!", 0, 0, 0, -1); run("zero_length_file", b, n, "init", 0, 0);
	/* embedded NUL inside the name and name == "init\0x" */
	n = put_ent(b, 0, "in", 0100755, 1, "z", 6); { memcpy(b + 110, "in\0it\0", 6); } run("embedded_nul_name", b, 110 + 8 + 4, "init", 1, 0);
	/* huge entry count: 8000 empty files, then missing and then present */
	{ size_t cap = 8000 * 124 + 4096; unsigned char *big = malloc(cap); size_t m = 0; for (int i = 0; i < 8000; i++) m = put_ent(big, m, "f", 0100644, 0, 0, -1); m = put_ent(big, m, "init", 0100755, 2, "ok", -1); m = put_ent(big, m, "TRAILER!!!", 0, 0, 0, -1); run("huge_count_present", big, m, "init", 0, 0); run("huge_count_missing", big, m, "nope", 0, -2); free(big); }
	/* chains where up4 would wrap if sizes were 32-bit: fsize 0xFFFFFFFD..FF in first entry */
	for (uint32_t fs = 0xFFFFFFFC; fs != 0; fs++) { n = put_ent(b, 0, "init", 0100755, 5, "hello", -1); char t[9]; snprintf(t, 9, "%08X", fs); memcpy(b + 6 + 8 * 6, t, 8); char lb[32]; snprintf(lb, sizeof lb, "fsize_%08X", fs); run(lb, b, n, "init", 0, -22); }
	/* NULL args via the API */
	{ const void *d; size_t s;
	  nullchk("null_buf", ax_mini_cpio_find(0, 10, "init", &d, &s));
	  nullchk("null_path", ax_mini_cpio_find(a, n, 0, &d, &s));
	  nullchk("null_data", ax_mini_cpio_find(a, n, "init", 0, &s));
	  nullchk("null_size", ax_mini_cpio_find(a, n, "init", &d, 0)); }
	/* byte-flip fuzz: valid archive (init + 2 more), flip every byte to 4 values, exact-size heap copy */
	{ unsigned char f[1024]; size_t m = put_ent(f, 0, "a", 0100644, 3, "xyz", -1); m = put_ent(f, m, "init", 0100755, 5, "hello", -1); m = put_ent(f, m, "TRAILER!!!", 0, 0, 0, -1);
	  static const unsigned char vals[] = { 0x00, 0xFF, 0x30, 0x46 }; int bad = 0;
	  for (size_t i = 0; i < m; i++) for (unsigned v = 0; v < sizeof vals; v++) { unsigned char *c = malloc(m); memcpy(c, f, m); c[i] = vals[v]; const void *d = (void *)1; size_t s = 9;
	    int r = ax_mini_cpio_find(c, m, "init", &d, &s); flips++;
	    if (!(r == 0 || r == -2 || r == -21 || r == -22)) bad++;
	    if (r == 0 && !((unsigned char *)d >= c && (unsigned char *)d + s <= c + m)) bad++;
	    free(c); }
	  cases++; if (bad) { fails++; printf("AXV-TEST FAIL hostile.byteflip bad=%d\n", bad); } else printf("AXV-TEST PASS hostile.byteflip %ld mutations all in-bounds\n", flips); }
	printf("# cases=%d flips=%ld fails=%d\n", cases, flips, fails);
	return fails ? 1 : 0;
}
