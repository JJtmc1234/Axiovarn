/* SPDX-License-Identifier: MIT */
/* Host-tested only: operates on a temp image file, never on a device. */
#define _GNU_SOURCE
#include "../../../tools/installer/wguard/wguard.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Join dir + "/" + name; exit 2 on truncation instead of using a cut-off path. */
static void pj(char *o, size_t n, const char *dir, const char *name)
{
	size_t a = strlen(dir), b = strlen(name);
	if (a + 1 + b + 1 > n) { fprintf(stderr, "scratch path too long\n"); exit(2); }
	memcpy(o, dir, a); o[a] = '/'; memcpy(o + a + 1, name, b + 1);
}


#include <limits.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
/* Scratch never on a RAM-backed fs. Candidates in order: $AXIOVARN_SCRATCH, $TMPDIR; a candidate is
 * ignored when its realpath is /tmp, /dev/shm, /run or below them. Fallback ~/.cache/axiovarn/scratch. */
static int ram_backed(const char *p)
{
	static const char *bad[] = { "/tmp", "/dev/shm", "/run", "/var/tmp-ram" };
	char rp[PATH_MAX];
	if (!realpath(p, rp)) return 1;          /* cannot resolve: do not trust it */
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		size_t l = strlen(bad[i]);
		if (!strncmp(rp, bad[i], l) && (rp[l] == 0 || rp[l] == '/')) return 1;
	}
	return 0;
}
static const char *scratch_root(char *buf, size_t n)
{
	const char *c[2] = { getenv("AXIOVARN_SCRATCH"), getenv("TMPDIR") };
	for (int i = 0; i < 2; i++)
		if (c[i] && *c[i] && !ram_backed(c[i])) return c[i];
	const char *h = getenv("HOME");
	snprintf(buf, n, "%s/.cache/axiovarn", h ? h : ".");
	mkdir(buf, 0700);
	snprintf(buf, n, "%s/.cache/axiovarn/scratch", h ? h : ".");
	mkdir(buf, 0700);
	return buf;
}
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } else printf("ok: %s\n", #c); } while (0)

/* Arm helper: supplies an explicitly empty protected list and a device id unless set. */
static int arm(wguard_t *g, const char *id)
{
	wg_set_protected_none(g);
	wg_set_context(g, id, "sha256:test");
	return wg_seal(g);
}

static int pre_calls, pre_ok = 1;
static int pre(void *c, const char *op, uint64_t o, uint64_t l) { (void)c; (void)op; (void)o; (void)l; pre_calls++; return pre_ok ? 0 : 1; }

static int be_w, be_s;
static ssize_t be_pw(void *c, int fd, const void *b, size_t n, uint64_t o) { (void)c; be_w++; return pwrite(fd, b, n, (off_t)o); }
static int be_fs(void *c, int fd) { (void)c; be_s++; return fsync(fd); }

static int short_mode;   /* 1: split every write in two; 2: fail after the first half */
static int short_calls;
static ssize_t be_short(void *c, int fd, const void *b, size_t n, uint64_t o)
{
	(void)c;
	if (short_mode == 1 && n > 1) return pwrite(fd, b, n / 2, (off_t)o);
	if (short_mode == 2) { if (short_calls++ == 0 && n > 1) return pwrite(fd, b, n / 2, (off_t)o); errno = EIO; return -1; }
	return pwrite(fd, b, n, (off_t)o);
}

/* Non-dumpable before main(): a constructor, because execve resets PR_SET_DUMPABLE and a wrapper
 * cannot do it. Archie's rule: no core dump, no journal entry, no desktop popup. */
__attribute__((constructor)) static void axv_nodump(void)
{
	struct rlimit z = {0, 0};
	prctl(PR_SET_DUMPABLE, 0);
	setrlimit(RLIMIT_CORE, &z);
}

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* never leave a core dump on Mother */
	{ struct rlimit z = {0, 0}; setrlimit(RLIMIT_CORE, &z); }
	if (wg_api_version() != WG_API_VERSION) { fprintf(stderr, "wguard header (%d) and library (%d) differ\n", WG_API_VERSION, wg_api_version()); return 2; }
	/* Always a fresh mkdtemp dir under $TMPDIR (never /tmp: see scratch_root); every file opened below is
	 * created inside it by this test. Nothing pre-existing is ever opened. */
	char dir[500];
	char rb[300]; const char *td = scratch_root(rb, sizeof rb);
	pj(dir, sizeof dir, td, "wgtestXXXXXX");
	if (!mkdtemp(dir)) { fprintf(stderr, "cannot create scratch dir under %s (path too long or unwritable)\n", td); return 2; }
	const char *base = dir;
	char img[600], log[256], lnk[256], buf[8192];
	pj(img, sizeof img, base, "disk.img");
	pj(log, sizeof log, base, "audit.jsonl");
	pj(lnk, sizeof lnk, base, "link.img");
	int f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600);
	memset(buf, 0xAA, sizeof buf);
	for (int i = 0; i < 16; i++) write(f, buf, sizeof buf); /* 128 KiB of 0xAA */
	close(f);
	symlink(img, lnk);
	int a = open(log, O_CREAT | O_WRONLY | O_APPEND | O_TRUNC, 0600);
	int e;

	CHECK(wg_open("/dev/null", a, &e) == NULL && e == WG_E_NOTREG);
	CHECK(wg_open(lnk, a, &e) == NULL && e == WG_E_NOTREG);
	CHECK(wg_open("relative.img", a, &e) == NULL && e == WG_E_NOTREG);
	{ char dl[600]; pj(dl, sizeof dl, base, "dirlink"); symlink(base, dl); char vp[600]; pj(vp, sizeof vp, dl, "disk.img");
	  CHECK(wg_open(vp, a, &e) == NULL && e == WG_E_NOTREG); unlink(dl); }   /* symlinked parent dir */
	CHECK(wg_open(img, -1, &e) == NULL && e == WG_E_AUDIT);

	wguard_t *g = wg_open(img, a, &e);
	CHECK(g && e == WG_OK);
	CHECK(wg_pwrite(g, "x", 1, 0) == WG_E_NOTSEALED);          /* default deny */
	CHECK(wg_allow(g, 4096, 8192, "esp") == WG_OK);
	CHECK(wg_allow(g, 8192, 4096, "dup") == WG_E_OVERLAP);
	CHECK(wg_allow(g, ~0ULL - 5, 100, "wrap") == WG_E_BADRANGE);
	CHECK(wg_allow(g, 12288, 4096, "root") == WG_OK);          /* adjacent */
	{ const char *z[1] = {0}; CHECK(wg_set_protected(g, z, 0) == WG_E_NOPROTLIST); }   /* empty array refused */
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);
	/* INV-57: cannot arm without a protected list and a device id. */
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);
	{
		char pl[600]; pj(pl, sizeof pl, base, "prot.txt");
		CHECK(wg_load_protected_file(g, pl) == WG_E_NOPROTLIST);          /* missing file */
		CHECK(wg_seal(g) == WG_E_NOPROTLIST);
		FILE *q = fopen(pl, "w"); fputs("# protected\nSERIAL-OTHER-OS\n\n  SERIAL-B  \n", q); fclose(q);
		CHECK(wg_load_protected_file(g, pl) == WG_OK);
		CHECK(wg_seal(g) == WG_E_NOPROTLIST);                              /* no device id yet */
		wg_set_context(g, "SERIAL-OTHER-OS", "sha256:t");
		CHECK(wg_seal(g) == WG_E_PROTECTED);                               /* protected device */
		wg_set_context(g, "SERIAL-B", "sha256:t");
		CHECK(wg_seal(g) == WG_E_PROTECTED);                               /* whitespace trimmed */
		wg_set_context(g, "SERIAL-TARGET", "sha256:t");
		CHECK(wg_pwrite(g, "x", 1, 4096) == WG_E_NOTSEALED);
		CHECK(wg_seal(g) == WG_OK);
		/* Missing/empty/truncated file must not become an empty list (W01 concern). */
		wguard_t *h = wg_open(img, a, &e);
		wg_set_context(h, "SERIAL-TARGET", "sha256:t");
		wg_set_protected_none(h);
		CHECK(wg_load_protected_file(h, "/nonexistent-wg-list") == WG_E_NOPROTLIST);
		CHECK(wg_seal(h) == WG_E_NOPROTLIST);                              /* failed load disarms */
		FILE *q2 = fopen(pl, "w"); fclose(q2);                             /* zero-byte file */
		CHECK(wg_load_protected_file(h, pl) == WG_E_NOPROTLIST);
		q2 = fopen(pl, "w"); fputs("# only a comment\n", q2); fclose(q2);
		CHECK(wg_load_protected_file(h, pl) == WG_E_NOPROTLIST);
		{ const char *bad[] = { "!none2\n", "!NONE\n", "! none\n", "!\n", "S1\n!x\n" };
		  for (size_t k = 0; k < 5; k++) { q2 = fopen(pl, "w"); fputs(bad[k], q2); fclose(q2);
		    CHECK(wg_load_protected_file(h, pl) == WG_E_NOPROTLIST && wg_protected_count(h) == 0); } }
		q2 = fopen(pl, "w"); fputs("!none\n", q2); fclose(q2);             /* explicit empty list */
		CHECK(wg_load_protected_file(h, pl) == WG_OK && wg_seal(h) == WG_OK);
		wg_close(h);
		unlink(pl);
	}
	CHECK(wg_allow(g, 0, 512, "late") == WG_E_SEALED);
	CHECK(wg_pwrite(g, "x", 1, 0) == WG_E_DENIED);             /* MBR/GPT header */
	CHECK(wg_pwrite(g, "x", 1, 4095) == WG_E_DENIED);          /* one byte before */
	CHECK(wg_pwrite(g, "x", 1, 16384) == WG_E_DENIED);         /* one byte after */
	CHECK(wg_pwrite(g, buf, 8000, 4096) == 8000);              /* inside */
	CHECK(wg_pwrite(g, buf, 8192, 8192) == WG_E_DENIED);       /* spans two adjacent ranges: INV-20, single range only */
	CHECK(wg_pwrite(g, buf, 512, 12288 - 256) == WG_E_DENIED); /* straddles the two labelled ranges (esp|root), TST-184 */
	CHECK(wg_pwrite(g, buf, 4096, 12288) == 4096);             /* wholly inside root */
	CHECK(wg_pwrite(g, buf, 2, 16383) == WG_E_DENIED);         /* straddles end */
	CHECK(wg_pwrite(g, buf, 1, ~0ULL) == WG_E_BADRANGE);       /* overflow */
	CHECK(wg_pwrite(g, buf, 1, wg_size(g) + 10) == WG_E_BADRANGE); /* no extend */
	CHECK(wg_pwrite(g, buf, 0, 4096) == WG_E_BADRANGE);
	/* TST-FS-8 style lease edges on [4096,16384): start-1 and end denied, start and end-1 allowed */
	CHECK(wg_pwrite(g, buf, 1, 4096) == 1);
	CHECK(wg_pwrite(g, buf, 1, 16383) == 1);
	CHECK(wg_zero(g, 4096, 4096) == WG_OK);
	CHECK(wg_zero(g, 0, 4096) == WG_E_DENIED);
	CHECK(wg_pread(g, buf, 4, 0) == 4);

	/* Data check: denied region untouched, allowed region changed. */
	unsigned char c;
	int v = open(img, O_RDONLY);
	pread(v, &c, 1, 0); CHECK(c == 0xAA);
	pread(v, &c, 1, 4096); CHECK(c == 0);
	close(v);

	/* TOCTOU: replace the file at the path; the held fd still points at the old
	 * inode, so identity is unchanged and writes go to the original only. Unlink
	 * makes nlink 0, which must be refused. */
	unlink(img);
	CHECK(wg_pwrite(g, buf, 1, 4096) == WG_E_SWAPPED);
	wg_close(g);

	/* Hook, alignment, context. */
	f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
	a = open(log, O_WRONLY | O_APPEND);
	g = wg_open(img, a, &e);
	wg_set_context(g, "serial=FAKE123", "sha256:abc");
	wg_set_protected_none(g);
	wg_set_align(g, 4096); wg_set_precheck(g, pre, NULL);
	wg_allow(g, 4096, 16384, "p1"); wg_seal(g);
	CHECK(wg_set_align(g, 512) == WG_E_SEALED);
	{ wguard_t *h = wg_open(img, a, &e); CHECK(wg_set_align(h, 1000) == WG_E_ALIGN); CHECK(wg_set_align(h, 256) == WG_E_ALIGN); CHECK(wg_set_align(h, 3072) == WG_E_ALIGN); CHECK(wg_set_align(h, 2048) == WG_OK); CHECK(wg_set_align(h, 512) == WG_OK); wg_close(h); }
	CHECK(wg_pwrite(g, buf, 4096, 4096) == 4096 && pre_calls == 1);
	CHECK(wg_pwrite(g, buf, 512, 4096) == WG_E_ALIGN);
	CHECK(wg_pwrite(g, buf, 4096, 4608) == WG_E_ALIGN);
	CHECK(wg_pwrite(g, buf, 4096, 0) == WG_E_DENIED && pre_calls == 1); /* hook not reached for out-of-range */
	pre_ok = 0;
	CHECK(wg_pwrite(g, buf, 4096, 8192) == WG_E_PRECHECK);
	CHECK(wg_zero(g, 8192, 4096) == WG_E_PRECHECK);
	pre_ok = 1;
	wg_close(g); close(a);
	{ FILE *q = fopen(log, "r"); char l2[700]; int ctx = 0;
	  while (fgets(l2, sizeof l2, q)) ctx += !!strstr(l2, "\"device\":\"serial=FAKE123\"") && strstr(l2, "\"plan\":\"sha256:abc\"");
	  fclose(q); CHECK(ctx >= 5); }
	unlink(img);

	/* Backend wrapper, sync barrier, copy helper. */
	{
		char src[600]; pj(src, sizeof src, base, "src.img");
		f = open(src, O_CREAT | O_RDWR | O_TRUNC, 0600); memset(buf, 0x5C, 8192); write(f, buf, 8192); close(f);
		f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
		a = open(log, O_WRONLY | O_APPEND);
		g = wg_open(img, a, &e);
		wg_backend_t be = { 0, be_pw, be_fs, 0 };
		wg_set_backend(g, &be);
		wg_allow(g, 8192, 8192, "p"); arm(g, "SERIAL-T");
		CHECK(wg_copy_from_file(g, src, 8192, 8192) == WG_OK && be_w >= 1);
		CHECK(wg_copy_from_file(g, src, 4096, 8192) == WG_E_DENIED);   /* starts before range */
		CHECK(wg_copy_from_file(g, src, 8192, 8193) == WG_E_DENIED);
		CHECK(wg_sync(g) == WG_OK && be_s == 1);
		wg_close(g); close(a);
		v = open(img, O_RDONLY); pread(v, &c, 1, 8192); CHECK(c == 0x5C); pread(v, &c, 1, 4095); CHECK(c == 0); close(v);
		unlink(img); unlink(src);
	}

	/* Path swap: rename the image away and put a different file at the path (INV-04). */
	{
		char orig[600]; pj(orig, sizeof orig, base, "orig.img");
		f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
		a = open(log, O_WRONLY | O_APPEND);
		g = wg_open(img, a, &e);
		wg_allow(g, 0, 4096, "p"); arm(g, "SERIAL-T");
		CHECK(wg_pwrite(g, buf, 1, 0) == 1);
		rename(img, orig);
		f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
		CHECK(wg_pwrite(g, buf, 1, 1) == WG_E_SWAPPED);
		unlink(img); symlink(orig, img);                         /* symlink at the path */
		CHECK(wg_pwrite(g, buf, 1, 2) == WG_E_SWAPPED);
		unlink(img); rename(orig, img);                          /* original restored */
		CHECK(wg_pwrite(g, buf, 1, 3) == 1);
		wg_close(g); close(a);
		FILE *q = fopen(log, "r"); char l2[700]; int sw = 0;
		while (fgets(l2, sizeof l2, q)) sw += !!strstr(l2, "\"deny\"") && strstr(l2, "\"file-swapped\"");
		fclose(q); CHECK(sw >= 2);
		unlink(img);
	}

	/* Short writes: completed by the guard; real failure is reported with a result record. */
	{
		f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
		char log2[600]; pj(log2, sizeof log2, base, "audit2.jsonl");
		a = open(log2, O_CREAT | O_WRONLY | O_APPEND | O_TRUNC, 0600);
		wguard_t *h = wg_open(img, a, &e);
		wg_backend_t sb = { 0, be_short, 0, 0 };
		wg_set_backend(h, &sb);
		wg_allow(h, 0, 8192, "p"); arm(h, "SERIAL-S");
		memset(buf, 0x77, 100);
		short_mode = 1;
		CHECK(wg_pwrite(h, buf, 100, 0) == 100);                    /* short writes retried */
		v = open(img, O_RDONLY); pread(v, &c, 1, 99); CHECK(c == 0x77); close(v);
		short_mode = 2; short_calls = 0;
		CHECK(wg_pwrite(h, buf, 100, 200) == WG_E_IO);              /* half landed, then EIO */
		wg_close(h); close(a);
		FILE *q = fopen(log2, "r"); char l2[700]; int part = 0, okr = 0;
		while (fgets(l2, sizeof l2, q)) { part += !!strstr(l2, "write-result") && strstr(l2, "\"written\":50") && strstr(l2, "partial"); okr += !!strstr(l2, "write-result") && strstr(l2, "\"written\":100") && strstr(l2, "\"ok\""); }
		fclose(q); CHECK(part == 1 && okr == 1);
		unlink(img); unlink(log2);
	}

	/* NULL and invalid arguments are rejected, never dereferenced (no fault, no core). */
	{
		char b1[8] = {0}; wguard_t *h = wg_open(img, a, &e); (void)h;
		CHECK(wg_open_v(WG_API_VERSION + 1, img, a, &e) == NULL && e == WG_E_VERSION);
	{ static char longp[6000]; memset(longp, 'a', sizeof longp - 1); longp[0] = '/'; longp[sizeof longp - 1] = 0;
	  CHECK(wg_open(longp, a, &e) == NULL && e != WG_OK);                 /* path longer than PATH_MAX */
	  longp[200] = 0; CHECK(wg_open(longp, a, &e) == NULL && e != WG_OK); }  /* long, nonexistent */
	CHECK(wg_open(NULL, a, &e) == NULL && wg_open(NULL, a, NULL) == NULL);
		CHECK(wg_allow(NULL, 0, 1, "x") == WG_E_ARG && wg_seal(NULL) == WG_E_ARG);
		CHECK(wg_set_context(NULL, "a", "b") == WG_E_ARG && wg_set_align(NULL, 512) == WG_E_ARG);
		CHECK(wg_set_precheck(NULL, pre, NULL) == WG_E_ARG && wg_set_backend(NULL, NULL) == WG_E_ARG);
		CHECK(wg_set_protected(NULL, NULL, 1) == WG_E_ARG && wg_set_protected_none(NULL) == WG_E_ARG);
		CHECK(wg_load_protected_file(NULL, "x") == WG_E_ARG);
		CHECK(wg_pread(NULL, b1, 1, 0) == WG_E_ARG && wg_pwrite(NULL, b1, 1, 0) == WG_E_ARG);
		CHECK(wg_zero(NULL, 0, 1) == WG_E_ARG && wg_sync(NULL) == WG_E_ARG);
		CHECK(wg_copy_from_file(NULL, "x", 0, 1) == WG_E_ARG);
		CHECK(wg_size(NULL) == 0 && wg_protected_count(NULL) == 0 && wg_protected_get(NULL, 0) == NULL);
		wg_close(NULL);
		if (h) {
			CHECK(wg_pwrite(h, NULL, 1, 0) == WG_E_ARG);
			CHECK(wg_pread(h, NULL, 1, 0) == WG_E_ARG);
			CHECK(wg_pread(h, b1, (size_t)-1, 0) == WG_E_ARG);
			CHECK(wg_pread(h, b1, 1, ~0ULL) == WG_E_ARG);
			CHECK(wg_copy_from_file(h, NULL, 0, 1) == WG_E_ARG);
			CHECK(wg_load_protected_file(h, NULL) == WG_E_NOPROTLIST);
			CHECK(wg_allow(h, 0, 1, NULL) == WG_OK);                          /* NULL label ok */
			CHECK(wg_set_context(h, NULL, NULL) == WG_OK && wg_seal(h) == WG_E_NOPROTLIST);
			{ const char *bad[2] = {"S1", NULL}; CHECK(wg_set_protected(h, bad, 2) == WG_E_NOPROTLIST); }
			CHECK(wg_set_protected(h, NULL, 1) == WG_E_NOPROTLIST);
			CHECK(wg_protected_get(h, 99) == NULL);
			wg_close(h);
		}
	}

	/* Fail closed when the audit log is unwritable. */
	f = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(f, 65536); close(f);
	int ro = open(log, O_RDONLY);
	CHECK(wg_open(img, ro, &e) == NULL && e == WG_E_AUDIT);
	int a2 = open(log, O_WRONLY | O_APPEND);
	g = wg_open(img, a2, &e);
	wg_allow(g, 0, 4096, "r"); arm(g, "SERIAL-T");
	close(a2);                                                  /* log now broken */
	CHECK(wg_pwrite(g, buf, 1, 0) == WG_E_AUDIT);
	wg_close(g);

	/* Audit log has entries and records denials. */
	FILE *fp = fopen(log, "r"); char line[512]; int den = 0, alw = 0;
	while (fgets(line, sizeof line, fp)) { den += !!strstr(line, "\"deny\""); alw += !!strstr(line, "\"write\"") && strstr(line, "\"allow\""); }
	fclose(fp);
	CHECK(den >= 6 && alw >= 2);
	{ char cmd[600]; pj(cmd, sizeof cmd, base, "disk.img"); unlink(cmd); unlink(lnk); unlink(log);
	  pj(cmd, sizeof cmd, base, "src.img"); unlink(cmd); pj(cmd, sizeof cmd, base, "orig.img"); unlink(cmd); rmdir(base); }
	printf("%s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
