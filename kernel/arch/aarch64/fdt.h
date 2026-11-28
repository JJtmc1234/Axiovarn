/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Minimal, freestanding, bounds-checked flattened device tree (FDT/DTB) reader.
 * No allocation, no libc. Every read is checked against the caller-supplied
 * length. Written for the AArch64 bring-up (T041): find the console node
 * named by /chosen/stdout-path and return its first `reg` entry.
 *
 * Limits: only #address-cells and #size-cells of 1 or 2 are supported, only
 * the first `reg` entry is returned, and `status = "disabled"` is NOT checked.
 * Lives under kernel/arch/aarch64 so the x86 build never compiles it.
 */
#ifndef AX_FDT_H
#define AX_FDT_H

#include <stddef.h>
#include <stdint.h>

enum ax_fdt_err {
	AX_FDT_OK = 0,
	AX_FDT_E_TRUNC = -1,     /* buffer shorter than header or totalsize */
	AX_FDT_E_MAGIC = -2,     /* not 0xd00dfeed */
	AX_FDT_E_VERSION = -3,   /* version < 17 or last_comp_version > 17 */
	AX_FDT_E_HEADER = -4,    /* offsets or sizes out of range or misaligned */
	AX_FDT_E_STRUCT = -5,    /* malformed structure block */
	AX_FDT_E_NOTFOUND = -6,  /* node or property absent */
	AX_FDT_E_CELLS = -7,     /* #address-cells or #size-cells not 1 or 2 */
	AX_FDT_E_REG = -8,       /* reg shorter than one entry */
	AX_FDT_E_PATH = -9       /* stdout-path or alias is not a usable path */
};

/*
 * Read totalsize from the first 8 bytes (`avail` must be >= 8) so the caller
 * knows how many bytes the blob claims. The value is NOT trusted: pass it,
 * together with the real buffer size, to the other functions as `len` only
 * after checking it against what is actually mapped.
 */
int ax_fdt_totalsize(const void *blob, size_t avail, size_t *out);

/* Validate the header and the structure block bounds. */
int ax_fdt_check(const void *blob, size_t len);

/*
 * Resolve /chosen/stdout-path (alias or absolute path, ":options" stripped)
 * and return the first reg entry of that node, using #address-cells and
 * #size-cells of its parent. Supported cell counts: 1 or 2 each.
 * On error nothing is written to *base and *size.
 */
int ax_fdt_stdout_reg(const void *blob, size_t len, uint64_t *base, uint64_t *size);

const char *ax_fdt_strerror(int err);

#endif
