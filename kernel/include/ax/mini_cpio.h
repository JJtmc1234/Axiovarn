/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/mini_cpio.h - minimal read-only cpio "newc" lookup (T043, L06).
 *
 * Interim reader so the first userspace boot can find /init in the Limine initramfs module before
 * L07's real rootfs (axfs/rootfs.h, ax_rootfs_init) is in the kernel. It is a pure function over a
 * memory buffer: no allocation, no copies, no VFS. The seam is "(ptr,len) of one ELF", so the boot
 * test does not change when the real reader replaces this one.
 *
 * Format: "070701" newc only (no CRC "070702", no gzip: the module must be an uncompressed archive).
 * LIMITS (found by L16-W04/L07): gzip is NOT understood (mkiso stages a gzip file as /boot/initramfs.cpio.gz so
 * the boot code can say so), and neither is "070702" (CRC newc). Duplicate names: this reader returns the FIRST
 * match, L07's unpacker the LAST (newc hard-link groups carry the data on the last link), so a first-match
 * result can be a size-0 entry: never use it for a trust decision; the real rootfs replaces it.
 * Names are matched after dropping leading "/" and "./". Only regular files are returned.
 * Every offset and size is bounds-checked against len with overflow-safe arithmetic; a malformed
 * archive returns an error, never reads outside [buf, buf+len). Entries after "TRAILER!!!" are ignored.
 */
#ifndef AX_MINI_CPIO_H
#define AX_MINI_CPIO_H

#include <stddef.h>

#define AX_MINI_CPIO_ENOENT (-2)   /* no entry with that name */
#define AX_MINI_CPIO_EINVAL (-22)  /* NULL argument, bad magic, truncated or overflowing archive */
#define AX_MINI_CPIO_EISDIR (-21)  /* entry exists but is not a regular file */

/* Look up `path` ("init", "/init" and "./init" are the same). On 0, *data points INTO buf at the file
 * bytes and *size is their length (a zero-length file gives *size 0). On error *data and *size are
 * untouched. */
int ax_mini_cpio_find(const void *buf, size_t len, const char *path, const void **data, size_t *size);

#endif
