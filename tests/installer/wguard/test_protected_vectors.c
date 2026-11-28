/* SPDX-License-Identifier: MIT */
/* Runs the shared protected-list vectors (tests/installer/vectors/protected-list.json, owned by
 * W05) against wguard.c. Host-tested only. Usage: test_protected_vectors <vectors.json>.
 * Opens only files it creates in its own mkdtemp dir. Minimal JSON reader, enough for the file. */
#define _GNU_SOURCE
#include "../../../tools/installer/wguard/wguard.h"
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


enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct J { int t; int b; double n; char *s; size_t len; struct J **kids; char **keys; size_t nk; } J;
static const char *P;

static void ws(void) { while (*P == ' ' || *P == '\n' || *P == '\t' || *P == '\r') P++; }
static J *val(void);
static char *str(size_t *len)
{
	size_t cap = 64, n = 0; char *o = malloc(cap);
	P++;
	while (*P && *P != '"') {
		unsigned c = (unsigned char)*P++;
		if (c == '\\') {
			c = (unsigned char)*P++;
			switch (c) { case 'n': c = '\n'; break; case 't': c = '\t'; break; case 'r': c = '\r'; break;
			case 'u': { char h[5] = {P[0], P[1], P[2], P[3], 0}; c = (unsigned)strtoul(h, 0, 16); P += 4; break; }
			default: break; }
		}
		if (n + 2 > cap) o = realloc(o, cap *= 2);
		o[n++] = (char)c;       /* vectors are ASCII */
	}
	P++; o[n] = 0; if (len) *len = n;
	return o;
}
static J *val(void)
{
	J *j = calloc(1, sizeof *j); ws();
	if (*P == '"') { j->t = J_STR; j->s = str(&j->len); }
	else if (*P == '[' || *P == '{') {
		char close = *P == '[' ? ']' : '}'; j->t = *P == '[' ? J_ARR : J_OBJ; P++; ws();
		while (*P != close) {
			if (j->t == J_OBJ) { ws(); size_t l; char *k = str(&l); ws(); P++; /* ':' */
				j->keys = realloc(j->keys, (j->nk + 1) * sizeof *j->keys); j->keys[j->nk] = k; }
			j->kids = realloc(j->kids, (j->nk + 1) * sizeof *j->kids); j->kids[j->nk++] = val(); ws();
			if (*P == ',') P++;
			ws();
		}
		P++;
	}
	else if (!strncmp(P, "true", 4)) { j->t = J_BOOL; j->b = 1; P += 4; }
	else if (!strncmp(P, "false", 5)) { j->t = J_BOOL; P += 5; }
	else if (!strncmp(P, "null", 4)) { P += 4; }
	else { char *e; j->t = J_NUM; j->n = strtod(P, &e); P = e; }
	return j;
}
static J *get(J *o, const char *k)
{
	for (size_t i = 0; o->t == J_OBJ && i < o->nk; i++) if (!strcmp(o->keys[i], k)) return o->kids[i];
	return NULL;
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
static int fails, total;
static char dir[500];

static char *expand(J *c, size_t *n)
{
	if (c->t == J_STR) { *n = c->len; return memcpy(malloc(c->len + 1), c->s, c->len + 1); }
	size_t cap = 1 << 16, l = 0; char *o = malloc(cap);
	J *lines = get(c, "lines");
	if (lines) {
		int count = (int)get(c, "count")->n;
		for (int i = 0; i < count; i++) l += (size_t)snprintf(o + l, cap - l, lines->s[0] ? "N%d\n" : "%d\n", i);
		J *extra = get(c, "extra");                    /* string appended after the generated lines */
		if (extra) { memcpy(o + l, extra->s, extra->len); l += extra->len; }
	} else {
		const char *pre = get(c, "prefix")->s, *rep = get(c, "repeat")->s, *suf = get(c, "suffix")->s;
		int times = (int)get(c, "times")->n;
		l += (size_t)snprintf(o + l, cap - l, "%s", pre);
		for (int i = 0; i < times; i++) { memcpy(o + l, rep, strlen(rep)); l += strlen(rep); }
		l += (size_t)snprintf(o + l, cap - l, "%s", suf);
	}
	*n = l; return o;
}

static int in_set(wguard_t *g, const char *s)
{
	for (size_t i = 0; i < wg_protected_count(g); i++) if (!strcmp(wg_protected_get(g, i), s)) return 1;
	return 0;
}

/* Non-dumpable before main(): a constructor, because execve resets PR_SET_DUMPABLE and a wrapper
 * cannot do it. Archie's rule: no core dump, no journal entry, no desktop popup. */
__attribute__((constructor)) static void axv_nodump(void)
{
	struct rlimit z = {0, 0};
	prctl(PR_SET_DUMPABLE, 0);
	setrlimit(RLIMIT_CORE, &z);
}

int main(int argc, char **argv)
{
	prctl(PR_SET_DUMPABLE, 0);
	{ struct rlimit z = {0, 0}; setrlimit(RLIMIT_CORE, &z); }
	if (wg_api_version() != WG_API_VERSION) { fprintf(stderr, "wguard header and library differ\n"); return 2; }
	if (argc < 2) { fprintf(stderr, "usage: %s vectors.json\n", argv[0]); return 2; }
	FILE *f = fopen(argv[1], "r"); if (!f) { perror("vectors"); return 2; }
	fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
	char *txt = calloc(1, (size_t)sz + 1); if (fread(txt, 1, (size_t)sz, f) != (size_t)sz) return 2; fclose(f);
	P = txt; J *root = val();

	char rb[300]; const char *td = scratch_root(rb, sizeof rb);
	pj(dir, sizeof dir, td, "wgvecXXXXXX");
	if (!mkdtemp(dir)) { fprintf(stderr, "cannot create scratch dir under %s (path too long or unwritable)\n", td); return 2; }
	char img[600], lst[300], lg[300];
	pj(img, sizeof img, dir, "disk.img"); pj(lst, sizeof lst, dir, "list"); pj(lg, sizeof lg, dir, "audit");
	int fd = open(img, O_CREAT | O_RDWR | O_TRUNC, 0600); ftruncate(fd, 4096); close(fd);
	int a = open(lg, O_CREAT | O_WRONLY | O_APPEND | O_TRUNC, 0600);

	J *fv = get(root, "file_vectors");
	for (size_t i = 0; i < fv->nk; i++) {
		J *v = fv->kids[i]; size_t n; char *c = expand(get(v, "content"), &n);
		int fl = open(lst, O_CREAT | O_WRONLY | O_TRUNC, 0600); if (write(fl, c, n) != (ssize_t)n) return 2; close(fl);
		int e; wguard_t *g = wg_open(img, a, &e);
		int rc = wg_load_protected_file(g, lst), want = get(v, "accept")->b, ok = 1;
		total++;
		if (want) {
			ok = rc == WG_OK;
			J *set = get(v, "set"), *sr = get(v, "set_repeat"), *sc = get(v, "set_count");
			size_t cnt = wg_protected_count(g);
			if (ok && set) { ok = cnt == set->nk; for (size_t k = 0; ok && k < set->nk; k++) ok = in_set(g, set->kids[k]->s); }
			else if (ok && sr) { int t = (int)get(sr, "times")->n; const char *r = get(sr, "repeat")->s; char *w = calloc(1, (size_t)t * strlen(r) + 1);
				for (int k = 0; k < t; k++) strcat(w, r);
				ok = cnt == 1 && in_set(g, w); free(w); }
			else if (ok && sc) ok = cnt == (size_t)sc->n;
			/* An accepted list must let the guard arm (non-protected id), a refused one must not. */
			if (ok) { wg_set_context(g, "UNLISTED-DEVICE", "h"); ok = wg_seal(g) == WG_OK; }
		} else {
			ok = rc == WG_E_NOPROTLIST && wg_protected_count(g) == 0;
			wg_set_context(g, "UNLISTED-DEVICE", "h"); ok = ok && wg_seal(g) == WG_E_NOPROTLIST;
		}
		if (!ok) { printf("FAIL file vector: %s (rc=%d)\n", get(v, "name")->s, rc); fails++; }
		wg_close(g); free(c);
	}

	J *mv = get(root, "match_vectors");
	for (size_t i = 0; i < mv->nk; i++) {
		J *v = mv->kids[i], *l = get(v, "list"); int e; wguard_t *g = wg_open(img, a, &e); total++;
		if (l->nk) {
			const char *arr[64]; for (size_t k = 0; k < l->nk; k++) arr[k] = l->kids[k]->s;
			wg_set_protected(g, arr, l->nk);
		} else wg_set_protected_none(g);   /* empty list in the vector = deliberate "!none" */
		wg_set_context(g, get(v, "device_serial")->s, "h");
		int rc = wg_seal(g), prot = get(v, "protected")->b;
		if (rc != (prot ? WG_E_PROTECTED : WG_OK)) { printf("FAIL match vector %zu (rc=%d)\n", i, rc); fails++; }
		wg_close(g);
	}

	/* api_type_vectors are Python types. C analogues only: list with an empty serial is refused,
	 * a one-element list is accepted, n=0 array is refused (C has wg_set_protected_none instead). */
	{
		int e; wguard_t *g = wg_open(img, a, &e); const char *bad[1] = {""}, *ok1[1] = {"S1"}, *none[1] = {0}; total += 3;
		if (wg_set_protected(g, bad, 1) != WG_E_NOPROTLIST) { printf("FAIL empty serial accepted\n"); fails++; }
		if (wg_set_protected(g, ok1, 1) != WG_OK) { printf("FAIL one serial refused\n"); fails++; }
		if (wg_set_protected(g, none, 0) != WG_E_NOPROTLIST) { printf("FAIL n=0 accepted\n"); fails++; }
		wg_close(g);
	}

	close(a); unlink(img); unlink(lst); unlink(lg); rmdir(dir);
	printf("%s: %d vector checks, %d failures\n", fails ? "FAILED" : "PASSED", total, fails);
	return fails != 0;
}
