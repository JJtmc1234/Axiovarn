/* SPDX-License-Identifier: LGPL-3.0-only */
/* wguard: default-deny write guard for block-IO on image files (T015 prototype). */
#ifndef WGUARD_H
#define WGUARD_H
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

/* Bump on any API/ABI change. A header and source from different revisions must fail loudly,
 * not corrupt a pointer: new-header + old-source fails to link (wg_open_v missing) or returns
 * WG_E_VERSION; callers using ctypes must compare wg_api_version() themselves. */
#define WG_API_VERSION 4
int wg_api_version(void);

typedef struct wguard wguard_t;

enum wg_err {
	WG_OK = 0,
	WG_E_DENIED = -1,      /* write not covered by the allow-list (or guard not sealed) */
	WG_E_NOTSEALED = -2,   /* writes attempted before wg_seal() */
	WG_E_SEALED = -3,      /* wg_allow() after wg_seal() */
	WG_E_BADRANGE = -4,    /* zero length, overflow, or beyond image size */
	WG_E_NOTREG = -5,      /* target is not a regular file (block devices refused) */
	WG_E_SWAPPED = -6,     /* file identity changed since open (TOCTOU) */
	WG_E_AUDIT = -7,       /* audit log could not be written: fail closed */
	WG_E_IO = -8,
	WG_E_NOMEM = -9,
	WG_E_NOPROTLIST = -13, /* seal refused: protected-serials list not supplied/readable, or no device id */
	WG_E_PROTECTED = -14,  /* seal refused: this device is on the protected list */
	WG_E_VERSION = -16,    /* header and library built from different API versions */
	WG_E_ARG = -15,        /* NULL or invalid argument: rejected, never dereferenced */
	WG_E_PRECHECK = -11,   /* pre-write hook refused (token or identity check failed) */
	WG_E_ALIGN = -12,      /* offset/length not a multiple of the configured sector size */
	WG_E_OVERLAP = -10     /* range overlaps an existing one with a different label */
};

/* Open an image file. Refuses symlinks (O_NOFOLLOW), anything that is not a regular
 * file, and any path under /dev/. audit_fd is an already open, append-only fd that
 * receives one JSON line per decision; it is mandatory. Returns NULL and sets *err. */
wguard_t *wg_open_v(int header_api_version, const char *path, int audit_fd, int *err);
wguard_t *wg_open(const char *path, int audit_fd, int *err);   /* unchecked; C callers use the macro */
#define wg_open(path, audit_fd, err) wg_open_v(WG_API_VERSION, (path), (audit_fd), (err))

/* Add [off, off+len) to the allow-list. Only before wg_seal(). */
int wg_allow(wguard_t *g, uint64_t off, uint64_t len, const char *label);

/* Identity and plan hash recorded in every audit line (INV-22). Call before wg_seal. */
int wg_set_context(wguard_t *g, const char *device_id, const char *plan_hash);

/* Authoritative protected-serials list (INV-57, INV-03). wg_seal() FAILS unless one of these
 * was called successfully and a non-empty device_id was set via wg_set_context, and also
 * fails if device_id appears on the list. File format: one serial per line; blank lines and
 * lines starting with '#' are ignored. A file with no serials must contain the line "!none"
 * (deliberately empty list); an empty, comment-only, unreadable or truncated file is an error
 * (fail closed). wg_set_protected(n=0) is REFUSED, so an empty array from a failed read cannot arm
 * the guard; use wg_set_protected_none() deliberately. Max 64 entries. */
int wg_load_protected_file(wguard_t *g, const char *path);
int wg_set_protected(wguard_t *g, const char *const *serials, size_t n);   /* n >= 1 */
int wg_set_protected_none(wguard_t *g);
/* Read back the loaded protected set (for tests and for the driver to display). */
size_t wg_protected_count(const wguard_t *g);
const char *wg_protected_get(const wguard_t *g, size_t i);   /* NULL if out of range */   /* the only in-code way to state "nothing is protected" */

/* Require offset and length to be multiples of sector (INV-21). 0 disables; otherwise a power
 * of two >= 512 (e.g. 512, 4096), anything else returns WG_E_ALIGN. */
int wg_set_align(wguard_t *g, uint32_t sector);

/* Hook run before EVERY write/zero, after range checks and before the write. Return 0 to
 * allow. Intended for single-use token consumption and device serial re-read
 * (INV-04, INV-07). op is "write" or "zero". Nonzero denies with WG_E_PRECHECK. */
typedef int (*wg_precheck_fn)(void *ctx, const char *op, uint64_t off, uint64_t len);
int wg_set_precheck(wguard_t *g, wg_precheck_fn fn, void *ctx);

/* Replaceable I/O backend, for test-only fault layers (FaultyBlockDevice, volatile cache,
 * reordering between barriers). All guard I/O goes through it; the guard's allow-list,
 * audit and prechecks still run first. fd is the guard's private fd: a backend may call
 * pread/pwrite/fsync on it but must not keep or leak it. NULL members use the libc call.
 * Not for production builds; set before wg_seal. */
typedef struct wg_backend {
	ssize_t (*pread)(void *ctx, int fd, void *buf, size_t n, uint64_t off);
	ssize_t (*pwrite)(void *ctx, int fd, const void *buf, size_t n, uint64_t off);
	int (*fsync)(void *ctx, int fd);   /* the flush barrier */
	void *ctx;
} wg_backend_t;
int wg_set_backend(wguard_t *g, const wg_backend_t *b);

/* Copy len bytes of a regular file into [dst_off, dst_off+len) through the normal write
 * checks (one audited write per chunk, whole range checked first). Used to place a
 * filesystem built in a scratch image into an allowed range. */
int wg_copy_from_file(wguard_t *g, const char *src_path, uint64_t dst_off, uint64_t len);

/* Freeze the allow-list. Writes are denied until this is called. */
int wg_seal(wguard_t *g);

/* Reads are always allowed (and audited). */
ssize_t wg_pread(wguard_t *g, void *buf, size_t n, uint64_t off);

/* Write n bytes at off. Succeeds only if the whole range is inside the allow-list.
 * Returns bytes written or a negative wg_err. Never extends the image. */
ssize_t wg_pwrite(wguard_t *g, const void *buf, size_t n, uint64_t off);

/* Zero-fill a range; same checks as wg_pwrite. */
int wg_zero(wguard_t *g, uint64_t off, uint64_t len);

int wg_sync(wguard_t *g);
uint64_t wg_size(const wguard_t *g);
void wg_close(wguard_t *g);
#endif
