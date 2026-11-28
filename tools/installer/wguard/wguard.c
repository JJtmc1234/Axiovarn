/* SPDX-License-Identifier: LGPL-3.0-only */
#define _GNU_SOURCE
#include "wguard.h"
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct range { uint64_t off, end; char label[48]; };

struct wguard {
	int fd, audit_fd, sealed;
	dev_t dev; ino_t ino;
	uint64_t size, seq;
	uint32_t align;
	int have_prot; size_t nprot; char prot[64][96];
	char path[4096];            /* canonical path recorded at open */
	char dev_id[96], plan[80];
	wg_backend_t be;
	wg_precheck_fn pre; void *pre_ctx;
	struct range *r; size_t n, cap;
};

static void json_str(char *o, size_t cap, const char *s)
{
	size_t j = 0;
	for (; *s && j + 7 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') { o[j++] = '\\'; o[j++] = c; }
		else if (c < 0x20) j += (size_t)snprintf(o + j, cap - j, "\\u%04x", c);
		else o[j++] = c;
	}
	o[j] = 0;
}

/* One JSONL line. Returns 0 on success; caller fails closed otherwise. */
static int audit(wguard_t *g, const char *op, uint64_t off, uint64_t len,
		 const char *decision, const char *reason, const char *label)
{
	char l[96], di[200], ph[170], line[700];
	json_str(l, sizeof l, label ? label : "");
	json_str(di, sizeof di, g->dev_id); json_str(ph, sizeof ph, g->plan);
	int n = snprintf(line, sizeof line,
		"{\"seq\":%llu,\"op\":\"%s\",\"off\":%llu,\"len\":%llu,\"decision\":\"%s\",\"reason\":\"%s\",\"range\":\"%s\",\"device\":\"%s\",\"plan\":\"%s\"}\n",
		(unsigned long long)++g->seq, op, (unsigned long long)off,
		(unsigned long long)len, decision, reason, l, di, ph);
	if (n <= 0 || (size_t)n >= sizeof line) return -1;
	ssize_t w = write(g->audit_fd, line, (size_t)n);
	return w == n ? 0 : -1;
}

#undef wg_open
int wg_api_version(void) { return WG_API_VERSION; }

wguard_t *wg_open_v(int hv, const char *path, int audit_fd, int *err)
{
	wguard_t *wg_open(const char *, int, int *);
	if (hv != WG_API_VERSION) { if (err) *err = WG_E_VERSION; return NULL; }
	return wg_open(path, audit_fd, err);
}

wguard_t *wg_open(const char *path, int audit_fd, int *err)
{
	int e = WG_OK;
	wguard_t *g = NULL;
	struct stat st;
	int fd = -1;
	if (audit_fd < 0 || !path) { e = WG_E_AUDIT; goto out; }
	if (strncmp(path, "/dev/", 5) == 0) { e = WG_E_NOTREG; goto out; }
	/* Absolute canonical path only: no symlinked parent directories, no relative paths. */
	{
		char rp[4096];
		if (path[0] != '/' || !realpath(path, rp) || strcmp(rp, path)) { e = WG_E_NOTREG; goto out; }
	}
	/* O_NONBLOCK avoids hanging on FIFOs; we reject non-regular files right after. */
	fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) { e = errno == ELOOP ? WG_E_NOTREG : WG_E_IO; goto out; }
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { e = WG_E_NOTREG; goto out; }
	g = calloc(1, sizeof *g);
	if (!g) { e = WG_E_NOMEM; goto out; }
	if (!realpath(path, g->path)) { e = WG_E_IO; free(g); g = NULL; goto out; }
	g->fd = fd; g->audit_fd = audit_fd;
	g->dev = st.st_dev; g->ino = st.st_ino; g->size = (uint64_t)st.st_size;
	fd = -1;
	if (audit(g, "open", 0, g->size, "allow", "image", path)) {
		close(g->fd); free(g); g = NULL; e = WG_E_AUDIT;
	}
out:
	if (fd >= 0) close(fd);
	if (err) *err = e;
	return g;
}

int wg_allow(wguard_t *g, uint64_t off, uint64_t len, const char *label)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	if (!len || off + len < off || off + len > g->size) return WG_E_BADRANGE;
	for (size_t i = 0; i < g->n; i++)
		if (off < g->r[i].end && g->r[i].off < off + len) return WG_E_OVERLAP;
	if (g->n == g->cap) {
		size_t c = g->cap ? g->cap * 2 : 8;
		struct range *p = realloc(g->r, c * sizeof *p);
		if (!p) return WG_E_NOMEM;
		g->r = p; g->cap = c;
	}
	struct range *r = &g->r[g->n++];
	r->off = off; r->end = off + len;
	snprintf(r->label, sizeof r->label, "%s", label ? label : "");
	if (audit(g, "allow", off, len, "allow", "range-added", r->label)) return WG_E_AUDIT;
	return WG_OK;
}

int wg_set_context(wguard_t *g, const char *device_id, const char *plan_hash)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	snprintf(g->dev_id, sizeof g->dev_id, "%s", device_id ? device_id : "");
	snprintf(g->plan, sizeof g->plan, "%s", plan_hash ? plan_hash : "");
	return WG_OK;
}

int wg_set_align(wguard_t *g, uint32_t sector)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	if (sector != 0 && (sector < 512 || (sector & (sector - 1)))) return WG_E_ALIGN;   /* power of two >= 512 */
	g->align = sector;
	return WG_OK;
}

int wg_set_precheck(wguard_t *g, wg_precheck_fn fn, void *ctx)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	g->pre = fn; g->pre_ctx = ctx;
	return WG_OK;
}

int wg_set_protected(wguard_t *g, const char *const *serials, size_t n)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	if (n == 0 || n > 64 || !serials) return WG_E_NOPROTLIST;
	for (size_t i = 0; i < n; i++) {
		if (!serials[i] || !*serials[i] || strlen(serials[i]) >= sizeof g->prot[0]) return WG_E_NOPROTLIST;
		strcpy(g->prot[i], serials[i]);
	}
	g->nprot = n; g->have_prot = 1;
	return WG_OK;
}

int wg_set_protected_none(wguard_t *g)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	g->nprot = 0; g->have_prot = 1;
	return WG_OK;
}

size_t wg_protected_count(const wguard_t *g) { return (g && g->have_prot) ? g->nprot : 0; }
const char *wg_protected_get(const wguard_t *g, size_t i) { return (g && g->have_prot && i < g->nprot) ? g->prot[i] : NULL; }

int wg_load_protected_file(wguard_t *g, const char *path)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	g->have_prot = 0; g->nprot = 0;
	struct stat st;
	FILE *fp = path ? fopen(path, "re") : NULL;
	if (!fp) return WG_E_NOPROTLIST;
	if (fstat(fileno(fp), &st) || !S_ISREG(st.st_mode)) { fclose(fp); return WG_E_NOPROTLIST; }
	char line[256]; int rc = WG_OK, saw_none = 0;
	while (fgets(line, sizeof line, fp)) {
		size_t l = strlen(line);
		if (l && line[l - 1] != '\n' && !feof(fp)) { rc = WG_E_NOPROTLIST; break; }   /* overlong line */
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ' || line[l - 1] == '\t')) line[--l] = 0;
		char *p = line; while (*p == ' ' || *p == '\t') p++;
		if (!*p || *p == '#') continue;
		if (!strcmp(p, "!none")) { saw_none = 1; continue; }
		if (*p == '!') { rc = WG_E_NOPROTLIST; break; }   /* only the exact line !none may start with ! */
		if (strlen(p) >= sizeof g->prot[0]) { rc = WG_E_NOPROTLIST; break; }
		int dup = 0;
		for (size_t k = 0; k < g->nprot; k++) if (!strcmp(g->prot[k], p)) dup = 1;
		if (dup) continue;                       /* set semantics: duplicates collapse */
		if (g->nprot >= 64) { rc = WG_E_NOPROTLIST; break; }
		strcpy(g->prot[g->nprot++], p);
	}
	if (ferror(fp)) rc = WG_E_NOPROTLIST;
	/* An empty or truncated file must not silently become an empty list. */
	if (!rc && !g->nprot && !saw_none) rc = WG_E_NOPROTLIST;
	if (!rc && g->nprot && saw_none) rc = WG_E_NOPROTLIST;
	fclose(fp);
	if (rc) { g->nprot = 0; return rc; }
	g->have_prot = 1;
	return WG_OK;
}

int wg_seal(wguard_t *g)
{
	if (!g) return WG_E_ARG;
	if (!g->have_prot || !g->dev_id[0]) {
		audit(g, "seal", 0, 0, "deny", "no-protected-list", "");
		return WG_E_NOPROTLIST;
	}
	for (size_t i = 0; i < g->nprot; i++)
		if (!strcmp(g->prot[i], g->dev_id)) {
			audit(g, "seal", 0, 0, "deny", "device-protected", "");
			return WG_E_PROTECTED;
		}
	g->sealed = 1;
	return audit(g, "seal", 0, 0, "allow", "sealed", "") ? WG_E_AUDIT : WG_OK;
}

static ssize_t b_pread(wguard_t *g, void *b, size_t n, uint64_t o)
{ return g->be.pread ? g->be.pread(g->be.ctx, g->fd, b, n, o) : pread(g->fd, b, n, (off_t)o); }
static ssize_t b_pwrite(wguard_t *g, const void *b, size_t n, uint64_t o)
{ return g->be.pwrite ? g->be.pwrite(g->be.ctx, g->fd, b, n, o) : pwrite(g->fd, b, n, (off_t)o); }
/* Write all n bytes: retries short writes and EINTR. Returns n, or -1 with *done set to bytes landed. */
static ssize_t b_pwrite_full(wguard_t *g, const void *b, size_t n, uint64_t o, size_t *done)
{
	size_t d = 0;
	while (d < n) {
		ssize_t w = b_pwrite(g, (const char *)b + d, n - d, o + d);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) { *done = d; return -1; }
		d += (size_t)w;
	}
	*done = d;
	return (ssize_t)d;
}

static int b_fsync(wguard_t *g)
{ return g->be.fsync ? g->be.fsync(g->be.ctx, g->fd) : fsync(g->fd); }

int wg_set_backend(wguard_t *g, const wg_backend_t *b)
{
	if (!g) return WG_E_ARG;
	if (g->sealed) return WG_E_SEALED;
	if (b) g->be = *b; else memset(&g->be, 0, sizeof g->be);
	return WG_OK;
}

static int audit_result(wguard_t *g, const char *op, uint64_t off, uint64_t len, uint64_t landed, int failed)
{
	char line[300];
	int n = snprintf(line, sizeof line,
		"{\"seq\":%llu,\"op\":\"%s-result\",\"off\":%llu,\"len\":%llu,\"written\":%llu,\"status\":\"%s\"}\n",
		(unsigned long long)++g->seq, op, (unsigned long long)off, (unsigned long long)len,
		(unsigned long long)landed, failed ? (landed ? "partial" : "failed") : "ok");
	return (n <= 0 || (size_t)n >= sizeof line || write(g->audit_fd, line, (size_t)n) != n) ? -1 : 0;
}

static int same_file(wguard_t *g)
{
	struct stat st, ps;
	/* The PATH must still name the inode we authorized (INV-04): lstat, so a symlink
	 * put at the path is also a mismatch. */
	if (lstat(g->path, &ps) || !S_ISREG(ps.st_mode) || ps.st_dev != g->dev || ps.st_ino != g->ino)
		return 0;
	return !fstat(g->fd, &st) && S_ISREG(st.st_mode) &&
	       st.st_dev == g->dev && st.st_ino == g->ino &&
	       st.st_nlink > 0 && (uint64_t)st.st_size >= g->size;
}

ssize_t wg_pread(wguard_t *g, void *buf, size_t n, uint64_t off)
{
	if (!g || (!buf && n) || n > (size_t)SSIZE_MAX || off > (uint64_t)INT64_MAX) return WG_E_ARG;
	if (audit(g, "read", off, n, "allow", "reads-open", "")) return WG_E_AUDIT;
	ssize_t r = b_pread(g, buf, n, off);
	return r < 0 ? WG_E_IO : r;
}

/* The whole [off,end) must sit inside ONE allowed range (INV-20). A write straddling two
 * adjacent ranges is denied; the plan layer coalesces ranges it wants treated as one. */
static const struct range *covering(wguard_t *g, uint64_t off, uint64_t end)
{
	for (size_t i = 0; i < g->n; i++)
		if (g->r[i].off <= off && end <= g->r[i].end) return &g->r[i];
	return NULL;
}

static int check_write(wguard_t *g, const char *op, uint64_t off, uint64_t len)
{
	const char *why = NULL; int rc = WG_OK;
	const struct range *hit = NULL;
	if (!g->sealed) { why = "not-sealed"; rc = WG_E_NOTSEALED; }
	else if (!len || off + len < off || off + len > g->size) { why = "bad-range"; rc = WG_E_BADRANGE; }
	else if (g->align && ((off | len) % g->align)) { why = "misaligned"; rc = WG_E_ALIGN; }
	else if (!same_file(g)) { why = "file-swapped"; rc = WG_E_SWAPPED; }
	else if (!(hit = covering(g, off, off + len))) { why = "not-in-allow-list"; rc = WG_E_DENIED; }
	if (!rc && g->pre && g->pre(g->pre_ctx, op, off, len)) { why = "precheck-failed"; rc = WG_E_PRECHECK; }
	/* Audit BEFORE acting: if the record cannot be written, the write does not happen. */
	if (audit(g, op, off, len, rc ? "deny" : "allow", rc ? why : "in-allow-list", hit ? hit->label : ""))
		return WG_E_AUDIT;
	return rc;
}

ssize_t wg_pwrite(wguard_t *g, const void *buf, size_t n, uint64_t off)
{
	if (!g || !buf || n > (size_t)SSIZE_MAX) return WG_E_ARG;
	int rc = check_write(g, "write", off, n);
	if (rc) return rc;
	size_t done = 0;
	ssize_t w = b_pwrite_full(g, buf, n, off, &done);
	/* Second record states what really landed; the pre-write "allow" only means permitted. */
	if (audit_result(g, "write", off, n, done, w < 0)) return WG_E_AUDIT;
	return w < 0 ? WG_E_IO : w;
}

int wg_zero(wguard_t *g, uint64_t off, uint64_t len)
{
	if (!g) return WG_E_ARG;
	int rc = check_write(g, "zero", off, len);
	if (rc) return rc;
	static const char z[4096];
	uint64_t start = off, total = len, landed = 0;
	int bad = 0;
	while (len) {
		size_t c = len < sizeof z ? (size_t)len : sizeof z, d;
		if (b_pwrite_full(g, z, c, off, &d) < 0) { landed += d; bad = 1; break; }
		off += c; len -= c; landed += c;
	}
	if (audit_result(g, "zero", start, total, landed, bad)) return WG_E_AUDIT;
	return bad ? WG_E_IO : WG_OK;
}

int wg_sync(wguard_t *g)
{
	if (!g) return WG_E_ARG;
	if (audit(g, "sync", 0, 0, "allow", "barrier", "")) return WG_E_AUDIT;
	return b_fsync(g) ? WG_E_IO : WG_OK;
}

int wg_copy_from_file(wguard_t *g, const char *src, uint64_t dst, uint64_t len)
{
	if (!g || !src) return WG_E_ARG;
	struct stat st;
	int rc = check_write(g, "copy", dst, len);   /* whole range checked up front */
	if (rc) return rc;
	int sfd = open(src, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (sfd < 0) return WG_E_IO;
	if (fstat(sfd, &st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size < len) { close(sfd); return WG_E_NOTREG; }
	char buf[65536];
	for (uint64_t done = 0; done < len; ) {
		size_t c = len - done < sizeof buf ? (size_t)(len - done) : sizeof buf;
		ssize_t r = pread(sfd, buf, c, (off_t)done);
		size_t d = 0;
		if (r <= 0 || b_pwrite_full(g, buf, (size_t)r, dst + done, &d) < 0) { audit_result(g, "copy", dst, len, done + d, 1); close(sfd); return WG_E_IO; }
		done += (uint64_t)r;
	}
	close(sfd);
	if (audit_result(g, "copy", dst, len, len, 0)) return WG_E_AUDIT;
	return WG_OK;
}
uint64_t wg_size(const wguard_t *g) { return g ? g->size : 0; }

void wg_close(wguard_t *g)
{
	if (!g) return;
	audit(g, "close", 0, 0, "allow", "closed", "");
	close(g->fd); free(g->r); free(g);
}
