/* SPDX-License-Identifier: GPL-3.0-only */
/* Minimal read-only cpio newc lookup. See ax/mini_cpio.h. Freestanding: no libc, no allocation. */
/* Built only into the first-userspace boot kernel (-DAX_USERSPACE_BOOT) or the host test (-DAX_HOST_TEST), so the
 * default kernel image stays byte-identical to one without this file. */
#if defined(AX_USERSPACE_BOOT) || defined(AX_HOST_TEST)
#include <ax/mini_cpio.h>
#include <stdint.h>

#define HDR 110u   /* "070701" + 13 fields of 8 hex digits */

static int hexval(unsigned char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* Field i (0 = c_ino ... 12 = c_check) of a header at p. Returns 0 and sets *out, or -1 on a non-hex digit. */
static int field(const unsigned char *p, int i, uint32_t *out)
{
	uint32_t v = 0;
	const unsigned char *f = p + 6 + 8 * i;

	for (int k = 0; k < 8; k++) {
		int d = hexval(f[k]);
		if (d < 0) return -1;
		v = (v << 4) | (uint32_t)d;
	}
	*out = v;
	return 0;
}

static size_t up4(size_t v) { return (v + 3u) & ~(size_t)3u; }

/* Skip any leading '/' and "./" so "/init", "./init" and "init" compare equal. */
static const char *norm(const char *s)
{
	for (;;) {
		if (*s == '/') s++;
		else if (s[0] == '.' && s[1] == '/') s += 2;
		else return s;
	}
}

int ax_mini_cpio_find(const void *buf, size_t len, const char *path, const void **data, size_t *size)
{
	const unsigned char *base = buf;
	size_t off = 0;

	if (!buf || !path || !data || !size) return AX_MINI_CPIO_EINVAL;
	path = norm(path);
	if (!*path) return AX_MINI_CPIO_EINVAL;

	for (;;) {
		uint32_t mode, fsize, nsize;
		const unsigned char *h;
		size_t name_off, data_off, name_len;

		if (off > len || len - off < HDR) return AX_MINI_CPIO_EINVAL;   /* truncated: no TRAILER */
		h = base + off;
		if (h[0] != '0' || h[1] != '7' || h[2] != '0' || h[3] != '7' || h[4] != '0' || h[5] != '1')
			return AX_MINI_CPIO_EINVAL;
		if (field(h, 1, &mode) || field(h, 6, &fsize) || field(h, 11, &nsize)) return AX_MINI_CPIO_EINVAL;
		if (nsize == 0) return AX_MINI_CPIO_EINVAL;

		name_off = off + HDR;
		if (nsize > len - name_off) return AX_MINI_CPIO_EINVAL;
		if (base[name_off + nsize - 1] != 0) return AX_MINI_CPIO_EINVAL;   /* name must be NUL terminated */
		name_len = nsize - 1;

		data_off = up4(name_off + nsize);          /* data starts 4-aligned from the archive start */
		if (data_off < name_off || data_off > len) return AX_MINI_CPIO_EINVAL;
		if (fsize > len - data_off) return AX_MINI_CPIO_EINVAL;

		{
			const char *name = (const char *)base + name_off;
			static const char trailer[] = "TRAILER!!!";
			size_t k;

			for (k = 0; k < sizeof trailer; k++)
				if (name[k] != trailer[k]) break;
			if (k == sizeof trailer && name_len == sizeof trailer - 1) return AX_MINI_CPIO_ENOENT;

			{
				const char *a = norm(name), *b = path;

				/* name_len bounds the comparison so a name without a NUL inside nsize can't run on */
				while (a < name + name_len && *a && *a == *b) { a++; b++; }
				if (a == name + name_len && *b == 0) {   /* whole name matched, nothing left of path */
					if ((mode & 0170000u) != 0100000u) return AX_MINI_CPIO_EISDIR;
					*data = base + data_off;
					*size = fsize;
					return 0;
				}
			}
		}

		off = up4(data_off + fsize);
		if (off < data_off) return AX_MINI_CPIO_EINVAL;
	}
}
#endif /* AX_USERSPACE_BOOT || AX_HOST_TEST */
