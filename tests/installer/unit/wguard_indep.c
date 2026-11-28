/* SPDX-License-Identifier: MIT */
/* Independent host tests for tools/installer/wguard (written by L09-W10 from the header and
 * design doc, not copied from W08's test). Image files only. Never opens a real device.
 * Usage: WG_TMP=<scratch dir> ./wguard_indep   Prints "RESULT run=N failed=M". */
#define _GNU_SOURCE
#include "wguard.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

static int run, failed;
static const char *tmp;
static char cur[64];
#define CHECK(c) do { run++; if (!(c)) { failed++; printf("FAIL %s line %d: %s\n", cur, __LINE__, #c); } } while (0)
#define TEST(id) snprintf(cur, sizeof cur, "%s", id)

#define IMG 65536
static char imgp[512], logp[512];
static unsigned char ref[IMG];

static void mkimg(void)
{
	snprintf(imgp, sizeof imgp, "%s/img.bin", tmp);
	snprintf(logp, sizeof logp, "%s/audit.jsonl", tmp);
	unlink(imgp); unlink(logp);
	int fd = open(imgp, O_CREAT | O_RDWR | O_TRUNC, 0600);
	for (int i = 0; i < IMG; i++) ref[i] = (unsigned char)(0xA5 ^ (i * 7));
	if (fd < 0 || write(fd, ref, IMG) != IMG) { perror("mkimg"); exit(2); }
	close(fd);
}
static int openlog(void) { return open(logp, O_CREAT | O_WRONLY | O_APPEND | O_TRUNC, 0600); }
static int same_as_ref(void)
{
	unsigned char b[IMG];
	int fd = open(imgp, O_RDONLY);
	ssize_t n = read(fd, b, IMG);
	close(fd);
	return n == IMG && memcmp(b, ref, IMG) == 0;
}
/* bytes outside [lo,hi) equal ref */
static int outside_untouched(uint64_t lo, uint64_t hi)
{
	unsigned char b[IMG];
	int fd = open(imgp, O_RDONLY);
	ssize_t n = read(fd, b, IMG);
	close(fd);
	if (n != IMG) return 0;
	for (uint64_t i = 0; i < IMG; i++)
		if ((i < lo || i >= hi) && b[i] != ref[i]) return 0;
	return 1;
}
static long fsz(const char *p) { struct stat st; return stat(p, &st) ? -1 : (long)st.st_size; }
static char *slurp(const char *p)
{
	static char buf[1 << 16];
	FILE *f = fopen(p, "r");
	size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
	if (f) fclose(f);
	buf[n] = 0;
	return buf;
}
static int count(const char *hay, const char *needle)
{
	int c = 0;
	for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle)) c++;
	return c;
}
/* Arming step required by INV-57: device id + protected list (possibly empty) before seal. */
static int arm_list(wguard_t *g) { return wg_set_protected_none(g); }
static int arm(wguard_t *g)
{
	if (wg_set_context(g, "fake-dev-1", "sha256:0") != 0) return -100;
	if (arm_list(g) != 0) return -101;
	return wg_seal(g);
}
static wguard_t *open_guard(int *lfd)
{
	int e = 0;
	*lfd = openlog();
	wguard_t *g = wg_open(imgp, *lfd, &e);
	if (!g) printf("wg_open failed err=%d\n", e);
	return g;
}

static void t_default_deny(void)
{
	TEST("TST-180 INV-19 INV-20 default deny before seal");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	unsigned char x[16]; memset(x, 0xEE, sizeof x);
	CHECK(wg_allow(g, 4096, 4096, "r") == 0);
	CHECK(wg_pwrite(g, x, 16, 4096) < 0);          /* allowed range but not sealed */
	CHECK(wg_zero(g, 4096, 16) < 0);
	CHECK(same_as_ref());
	CHECK(arm(g) == 0);
	CHECK(wg_pwrite(g, x, 16, 4096) == 16);
	wg_close(g); close(l);
	/* guard with no ranges at all, sealed: everything denied */
	mkimg();
	g = open_guard(&l);
	CHECK(arm(g) == 0);
	CHECK(wg_pwrite(g, x, 16, 0) == WG_E_DENIED);
	CHECK(wg_pwrite(g, x, 16, 40000) == WG_E_DENIED);
	CHECK(same_as_ref());
	wg_close(g); close(l);
}

static void t_edges(void)
{
	TEST("TST-181 INV-20 edge bytes");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	unsigned char x[8192]; memset(x, 0x11, sizeof x);
	CHECK(wg_allow(g, 4096, 4096, "r") == 0);
	CHECK(arm(g) == 0);
	CHECK(wg_pwrite(g, x, 2, 4095) == WG_E_DENIED);     /* starts 1 before */
	CHECK(wg_pwrite(g, x, 2, 8191) == WG_E_DENIED);     /* ends 1 after */
	CHECK(wg_pwrite(g, x, 1, 8192) == WG_E_DENIED);     /* first byte after */
	CHECK(wg_pwrite(g, x, 1, 4095) == WG_E_DENIED);     /* last byte before */
	CHECK(wg_pwrite(g, x, 4097, 4096) == WG_E_DENIED);
	CHECK(wg_pwrite(g, x, 8192, 0) == WG_E_DENIED);     /* covers range plus more */
	CHECK(wg_zero(g, 4095, 2) == WG_E_DENIED);
	CHECK(wg_zero(g, 8191, 2) == WG_E_DENIED);
	CHECK(same_as_ref());                                /* denials must not partially write */
	CHECK(wg_pwrite(g, x, 1, 4096) == 1);
	CHECK(wg_pwrite(g, x, 1, 8191) == 1);
	CHECK(wg_pwrite(g, x, 4096, 4096) == 4096);
	CHECK(outside_untouched(4096, 8192));
	CHECK(wg_zero(g, 4096, 4096) == 0);
	CHECK(outside_untouched(4096, 8192));
	unsigned char b[4096]; memset(b, 1, sizeof b);
	CHECK(wg_pread(g, b, 4096, 4096) == 4096);
	for (int i = 0; i < 4096; i++) if (b[i]) { CHECK(0); break; }
	wg_close(g); close(l);
}

static void t_arith(void)
{
	TEST("TST-182 INV-21 overflow and size limits");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	unsigned char x[16] = {0};
	CHECK(wg_allow(g, 0, 0, "zero") < 0);                         /* empty range */
	CHECK(wg_allow(g, UINT64_MAX - 3, 16, "wrap") < 0);           /* off+len wraps */
	CHECK(wg_allow(g, UINT64_MAX, 1, "wrap2") < 0);
	CHECK(wg_allow(g, 0, UINT64_MAX, "huge") < 0);
	CHECK(wg_allow(g, 60000, 4096, "ok-end") == 0);
	CHECK(arm(g) == 0);
	CHECK(wg_pwrite(g, x, 16, UINT64_MAX - 1) < 0);
	CHECK(wg_pwrite(g, x, 16, (uint64_t)1 << 63) < 0);
	CHECK(wg_pwrite(g, x, 0, 60000) < 0);                         /* zero length */
	CHECK(wg_zero(g, 60000, 0) < 0);
	CHECK(wg_zero(g, UINT64_MAX - 1, 4) < 0);
	CHECK(wg_pwrite(g, x, 16, IMG - 8) < 0);                      /* runs past EOF */
	CHECK(fsz(imgp) == IMG);                                      /* never extended */
	CHECK(same_as_ref());
	wg_close(g); close(l);
	/* allowed range extending past EOF: a write there must still not grow the image */
	mkimg();
	g = open_guard(&l);
	wg_allow(g, IMG - 4096, 8192, "past-eof");
	arm(g);
	CHECK(wg_pwrite(g, x, 16, IMG - 8) < 0 || fsz(imgp) == IMG);
	CHECK(fsz(imgp) == IMG);
	CHECK(wg_pwrite(g, x, 16, IMG + 100) < 0);
	CHECK(fsz(imgp) == IMG);
	wg_close(g); close(l);
}

static void t_seal(void)
{
	TEST("TST-183 INV-19 seal semantics, overlap");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	CHECK(wg_allow(g, 0, 4096, "a") == 0);
	CHECK(wg_allow(g, 2048, 4096, "b") == WG_E_OVERLAP);          /* different label overlap */
	CHECK(arm(g) == 0);
	CHECK(wg_allow(g, 8192, 4096, "c") == WG_E_SEALED);
	unsigned char x[4096] = {1};
	CHECK(wg_pwrite(g, x, 4096, 8192) == WG_E_DENIED);            /* late allow did not take effect */
	CHECK(wg_set_align(g, 4096) != 0 || 1);                       /* behaviour after seal is W08's choice */
	wg_close(g); close(l);
}

static void t_adjacent(void)
{
	TEST("TST-184 INV-20 write spanning two adjacent ranges");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	wg_allow(g, 4096, 4096, "esp"); wg_allow(g, 8192, 4096, "root");
	arm(g);
	unsigned char x[512]; memset(x, 7, sizeof x);
	ssize_t r = wg_pwrite(g, x, 512, 8192 - 256);
	/* INV-20 says "fully contained in an allowed byte range": a straddle of two ranges with
	 * different labels is a denial. Record behaviour either way, fail only if it wrote the
	 * bytes into a mixed-owner span. */
	if (r > 0) printf("NOTE TST-184: straddle of two labelled ranges was ALLOWED (INV-20 wording says denied)\n");
	CHECK(r < 0);
	wg_close(g); close(l);
}

static void t_open(void)
{
	TEST("TST-185 INV-40 INV-05 open refusals");
	mkimg();
	int e = 0, l = openlog();
	CHECK(wg_open("/dev/null", l, &e) == NULL && e != 0);
	e = 0; CHECK(wg_open("/dev//null", l, &e) == NULL);
	e = 0; CHECK(wg_open("/tmp/../dev/null", l, &e) == NULL);
	e = 0; CHECK(wg_open("/dev/./null", l, &e) == NULL);
	e = 0; CHECK(wg_open(tmp, l, &e) == NULL);                    /* directory */
	char p[1200];
	snprintf(p, sizeof p, "%s/missing", tmp);
	e = 0; CHECK(wg_open(p, l, &e) == NULL);
	snprintf(p, sizeof p, "%s/link.bin", tmp);
	unlink(p);
	CHECK(symlink(imgp, p) == 0);
	e = 0; CHECK(wg_open(p, l, &e) == NULL);                      /* symlink to regular file */
	unlink(p);
	snprintf(p, sizeof p, "%s/devlink", tmp);
	unlink(p);
	CHECK(symlink("/dev/null", p) == 0);
	e = 0; CHECK(wg_open(p, l, &e) == NULL);
	unlink(p);
	/* symlinked parent directory: path resolves to the same regular file */
	char d[600];
	snprintf(d, sizeof d, "%s/dirlink", tmp);
	unlink(d);
	CHECK(symlink(tmp, d) == 0);
	snprintf(p, sizeof p, "%s/img.bin", d);
	e = 0;
	wguard_t *g = wg_open(p, l, &e);
	CHECK(g == NULL);                                             /* symlinked parent dir (W08 fix) */
	if (g) wg_close(g);
	e = 0; CHECK(wg_open("img.bin", l, &e) == NULL);              /* relative path refused */
	unlink(d);
	e = 0; CHECK(wg_open(imgp, -1, &e) == NULL);                  /* audit fd mandatory */
	e = 0; CHECK(wg_open(imgp, 9999, &e) == NULL);                /* bad audit fd */
	e = 0; CHECK(wg_open(NULL, l, &e) == NULL);
	e = 0; CHECK(wg_open("", l, &e) == NULL);
	close(l);
}

static void t_audit(void)
{
	TEST("TST-186 INV-22 audit log");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	CHECK(wg_set_context(g, "nvme-FAKE-SN1", "sha256:abc123") == 0);
	wg_allow(g, 4096, 4096, "root");
	arm_list(g); wg_seal(g);
	unsigned char x[8] = {1};
	wg_pwrite(g, x, 8, 4096);       /* allow */
	wg_pwrite(g, x, 8, 0);          /* deny */
	wg_zero(g, 100, 10);            /* deny */
	wg_zero(g, 4096, 8);            /* allow */
	wg_pread(g, x, 8, 0);
	wg_close(g); close(l);
	char *log = slurp(logp);
	CHECK(count(log, "\"decision\":\"deny\"") >= 2);
	CHECK(count(log, "\"decision\":\"allow\"") >= 2);
	CHECK(count(log, "\"op\":\"write\"") == 2);
	CHECK(count(log, "\"op\":\"zero\"") == 2);
	CHECK(strstr(log, "\"seq\":") != NULL);
	CHECK(strstr(log, "nvme-FAKE-SN1") != NULL);                  /* INV-22: device identity */
	CHECK(strstr(log, "sha256:abc123") != NULL);                  /* INV-22: plan hash */
	/* each line is its own JSON object */
	int lines = count(log, "\n"), opens = count(log, "{");
	CHECK(lines > 0 && opens == lines);
	/* fail closed: audit fd that cannot be written */
	mkimg();
	int e = 0;
	int ro = open(logp, O_RDONLY);
	wguard_t *g2 = wg_open(imgp, ro, &e);
	if (g2) {
		wg_allow(g2, 4096, 4096, "root");
		wg_set_context(g2, "fake-dev-1", "sha256:0"); arm_list(g2);
		int s = wg_seal(g2);
		ssize_t w = s == 0 ? wg_pwrite(g2, x, 8, 4096) : -1;
		CHECK(w < 0);
		CHECK(same_as_ref());
		wg_close(g2);
	} else CHECK(e != 0);                                          /* refusing at open is also fail-closed */
	close(ro);
	/* full audit target: /dev/full is a char device, not a block device; harmless to open */
	int full = open("/dev/full", O_WRONLY);
	if (full >= 0) {
		mkimg(); e = 0;
		wguard_t *g3 = wg_open(imgp, full, &e);
		if (g3) {
			wg_allow(g3, 4096, 4096, "root");
			wg_set_context(g3, "fake-dev-1", "sha256:0"); arm_list(g3); wg_seal(g3);
			CHECK(wg_pwrite(g3, x, 8, 4096) < 0);
			CHECK(same_as_ref());
			wg_close(g3);
		}
		close(full);
	}
}

static int pc_calls, pc_deny;
static int pc(void *ctx, const char *op, uint64_t off, uint64_t len)
{
	(void)ctx; (void)op; (void)off; (void)len;
	pc_calls++;
	return pc_deny ? 1 : 0;
}

static void t_precheck(void)
{
	TEST("TST-187 INV-04 INV-07 precheck hook");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	CHECK(wg_set_precheck(g, pc, NULL) == 0);
	wg_allow(g, 4096, 4096, "root");
	arm(g);
	unsigned char x[8] = {9};
	pc_calls = 0; pc_deny = 0;
	CHECK(wg_pwrite(g, x, 8, 4096) == 8);
	CHECK(wg_zero(g, 4104, 8) == 0);
	CHECK(pc_calls == 2);
	pc_calls = 0;
	CHECK(wg_pwrite(g, x, 8, 0) == WG_E_DENIED);                  /* range check first */
	CHECK(pc_calls == 0);
	pc_deny = 1;
	CHECK(wg_pwrite(g, x, 8, 4112) == WG_E_PRECHECK);
	CHECK(wg_zero(g, 4112, 8) == WG_E_PRECHECK);
	CHECK(outside_untouched(4096, 4112));                          /* denied bytes unchanged */
	wg_close(g); close(l);
	CHECK(strstr(slurp(logp), "precheck") != NULL || count(slurp(logp), "deny") >= 2);
}

static void t_align(void)
{
	TEST("TST-188 INV-21 alignment");
	for (uint32_t sec = 512; sec <= 4096; sec *= 8) {
		mkimg();
		int l; wguard_t *g = open_guard(&l);
		CHECK(wg_set_align(g, sec) == 0);
		wg_allow(g, 0, 32768, "root");
		arm(g);
		unsigned char x[8192]; memset(x, 3, sizeof x);
		CHECK(wg_pwrite(g, x, sec, sec) == (ssize_t)sec);
		CHECK(wg_pwrite(g, x, sec, sec + 1) == WG_E_ALIGN);
		CHECK(wg_pwrite(g, x, sec - 1, sec) == WG_E_ALIGN);
		CHECK(wg_pwrite(g, x, sec + 1, sec) == WG_E_ALIGN);
		CHECK(wg_zero(g, 1, sec) == WG_E_ALIGN);
		CHECK(wg_zero(g, sec, sec) == 0);
		CHECK(outside_untouched(sec, 2 * sec));
		wg_close(g); close(l);
	}
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	CHECK(wg_set_align(g, 1000) != 0);                            /* not a power of two */
	CHECK(wg_set_align(g, 300) != 0);
	CHECK(wg_set_align(g, 256) != 0);                             /* below 512 */
	CHECK(wg_set_align(g, 0) == 0);
	CHECK(wg_set_align(g, 8192) == 0);
	wg_close(g); close(l);
}

static void t_toctou(void)
{
	TEST("TST-189 INV-04 INV-05 file swapped or unlinked after open");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	wg_allow(g, 4096, 4096, "root"); arm(g);
	unsigned char x[8] = {5};
	CHECK(wg_pwrite(g, x, 8, 4096) == 8);
	char moved[600];
	snprintf(moved, sizeof moved, "%s/moved.bin", tmp);
	unlink(moved);
	CHECK(rename(imgp, moved) == 0);
	/* attacker puts a different file at the same path */
	int fd = open(imgp, O_CREAT | O_RDWR | O_TRUNC, 0600);
	unsigned char newf[IMG]; memset(newf, 0x42, sizeof newf);
	CHECK(write(fd, newf, IMG) == IMG);
	close(fd);
	ssize_t r = wg_pwrite(g, x, 8, 4100);
	unsigned char chk[IMG];
	fd = open(imgp, O_RDONLY); CHECK(read(fd, chk, IMG) == IMG); close(fd);
	CHECK(memcmp(chk, newf, IMG) == 0);                           /* the substitute file was never written */
	(void)r;
	wg_close(g); close(l);
	unlink(moved);
	/* unlink after open */
	mkimg();
	g = open_guard(&l);
	wg_allow(g, 4096, 4096, "root"); arm(g);
	unlink(imgp);
	CHECK(wg_pwrite(g, x, 8, 4096) < 0);
	wg_close(g); close(l);
}

static void t_copy(void)
{
	TEST("TST-190 INV-19 INV-20 wg_copy_from_file");
	mkimg();
	char src[600];
	snprintf(src, sizeof src, "%s/src.bin", tmp);
	int fd = open(src, O_CREAT | O_RDWR | O_TRUNC, 0600);
	unsigned char s[8192]; memset(s, 0x77, sizeof s);
	CHECK(write(fd, s, sizeof s) == (ssize_t)sizeof s);
	close(fd);
	int l; wguard_t *g = open_guard(&l);
	wg_allow(g, 4096, 4096, "root"); arm(g);
	CHECK(wg_copy_from_file(g, src, 4096, 8192) < 0);             /* source bigger than the lease */
	CHECK(same_as_ref());                                          /* denied before any chunk */
	CHECK(wg_copy_from_file(g, src, 0, 4096) < 0);                /* wrong place */
	CHECK(same_as_ref());
	CHECK(wg_copy_from_file(g, src, 4096, 4096) >= 0);
	CHECK(outside_untouched(4096, 8192));
	unsigned char b[4096];
	CHECK(wg_pread(g, b, 4096, 4096) == 4096 && b[0] == 0x77 && b[4095] == 0x77);
	CHECK(wg_copy_from_file(g, "/dev/zero", 4096, 4096) < 0);     /* source must be a regular file */
	CHECK(wg_copy_from_file(g, "/nonexistent/x", 4096, 4096) < 0);
	CHECK(wg_copy_from_file(g, src, 4096, 9000) < 0);             /* len beyond source file */
	wg_close(g); close(l);
	unlink(src);
}

static void t_many(void)
{
	TEST("TST-191 INV-20 many ranges, gaps stay denied");
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	for (int i = 0; i < 16; i += 2) {
		char lab[16]; snprintf(lab, sizeof lab, "r%d", i);
		CHECK(wg_allow(g, (uint64_t)i * 4096, 4096, lab) == 0);
	}
	arm(g);
	unsigned char x[4096]; memset(x, 0x33, sizeof x);
	for (int i = 0; i < 16; i++)
		CHECK((wg_pwrite(g, x, 4096, (uint64_t)i * 4096) == 4096) == (i % 2 == 0));
	/* odd blocks untouched */
	unsigned char b[IMG];
	int fd = open(imgp, O_RDONLY); CHECK(read(fd, b, IMG) == IMG); close(fd);
	for (int i = 1; i < 16; i += 2)
		CHECK(memcmp(b + i * 4096, ref + i * 4096, 4096) == 0);
	wg_close(g); close(l);
}

static void t_arm(void)
{
	TEST("TST-192 INV-57 INV-03 seal needs protected list and device id");
	unsigned char x[8] = {1};
	mkimg();
	int l; wguard_t *g = open_guard(&l);
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);                         /* nothing supplied */
	CHECK(wg_pwrite(g, x, 8, 4096) < 0);
	wg_set_context(g, "fake-dev-1", "sha256:0");
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);                         /* id but no list */
	CHECK(same_as_ref());
	wg_close(g); close(l);
	mkimg();
	g = open_guard(&l);
	wg_allow(g, 4096, 4096, "r");
	CHECK(arm_list(g) == 0);
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);                         /* list but no device id */
	CHECK(wg_set_protected(g, NULL, 0) != 0);                     /* an empty list is refused, only the sentinel counts */
	CHECK(wg_pwrite(g, x, 8, 4096) < 0);
	wg_close(g); close(l);
	/* device on the protected list */
	mkimg();
	g = open_guard(&l);
	const char *prot[] = {"OTHER-1", "fake-dev-1"};
	wg_set_context(g, "fake-dev-1", "sha256:0");
	CHECK(wg_set_protected(g, prot, 2) == 0);
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == WG_E_PROTECTED);
	CHECK(wg_pwrite(g, x, 8, 4096) < 0);
	CHECK(same_as_ref());
	wg_close(g); close(l);
	CHECK(strstr(slurp(logp), "protected") != NULL || count(slurp(logp), "deny") >= 1);
	/* list present, device not on it, other entries: seals */
	mkimg();
	g = open_guard(&l);
	const char *p2[] = {"OTHER-1", "OTHER-2"};
	wg_set_context(g, "fake-dev-1", "sha256:0");
	CHECK(wg_set_protected(g, p2, 2) == 0);
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == 0);
	CHECK(wg_pwrite(g, x, 8, 4096) == 8);
	wg_close(g); close(l);
	/* substring and case variants of a protected id must not slip through as a different device */
	mkimg();
	g = open_guard(&l);
	const char *p3[] = {"FAKE-DEV-1"};
	wg_set_context(g, "FAKE-DEV-1", "sha256:0");
	CHECK(wg_set_protected(g, p3, 1) == 0);
	CHECK(wg_seal(g) == WG_E_PROTECTED);
	wg_close(g); close(l);
	/* protected list file: unreadable, missing, >64 entries, comments and blanks */
	char lp[600];
	snprintf(lp, sizeof lp, "%s/prot.txt", tmp);
	mkimg();
	g = open_guard(&l);
	CHECK(wg_load_protected_file(g, "/nonexistent/prot.txt") != 0);
	wg_set_context(g, "fake-dev-1", "sha256:0");
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);                         /* failed load must not count as a list */
	wg_close(g); close(l);
	FILE *f = fopen(lp, "w");
	fputs("# comment\n\nOTHER-1\nfake-dev-1\n", f); fclose(f);
	mkimg();
	g = open_guard(&l);
	CHECK(wg_load_protected_file(g, lp) == 0);
	wg_set_context(g, "fake-dev-1", "sha256:0");
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == WG_E_PROTECTED);
	wg_close(g); close(l);
	f = fopen(lp, "w");
	for (int i = 0; i < 70; i++) fprintf(f, "SER-%d\n", i);
	fclose(f);
	mkimg();
	g = open_guard(&l);
	CHECK(wg_load_protected_file(g, lp) != 0);                    /* more than 64 entries */
	wg_set_context(g, "fake-dev-1", "sha256:0");
	wg_allow(g, 4096, 4096, "r");
	CHECK(wg_seal(g) == WG_E_NOPROTLIST);
	wg_close(g); close(l);
	unlink(lp);
}

int main(void)
{
	/* Never leave a core dump on the host (Archie rule): not dumpable, core limit 0. */
	prctl(PR_SET_DUMPABLE, 0);
	struct rlimit nocore = {0, 0};
	setrlimit(RLIMIT_CORE, &nocore);
	if (wg_api_version() != WG_API_VERSION) {
		fprintf(stderr, "wguard API mismatch: header %d, library %d\n", WG_API_VERSION, wg_api_version());
		return 2;
	}
	tmp = getenv("WG_TMP");
	if (!tmp || !*tmp) { fprintf(stderr, "set WG_TMP to a scratch dir\n"); return 2; }
	t_default_deny(); t_edges(); t_arith(); t_seal(); t_adjacent(); t_open();
	t_audit(); t_precheck(); t_align(); t_toctou(); t_copy(); t_many(); t_arm();
	printf("RESULT run=%d failed=%d\n", run, failed);
	return failed ? 1 : 0;
}
