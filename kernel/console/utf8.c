/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/utf8.h>

void ax_utf8_init(struct ax_utf8 *d)
{
	d->cp = 0;
	d->left = 0;
	d->lo = 0x80;
	d->hi = 0xBF;
}

int ax_utf8_feed(struct ax_utf8 *d, uint8_t b, uint32_t out[2])
{
	int n = 0;

	if (d->left) {
		if (b >= d->lo && b <= d->hi) {
			d->cp = (d->cp << 6) | ((uint32_t)b & 0x3Fu);
			d->lo = 0x80;
			d->hi = 0xBF;
			if (--d->left == 0)
				out[n++] = d->cp;
			return n;
		}
		/* Invalid continuation: flush subpart as one U+FFFD, reprocess b. */
		out[n++] = AX_UTF8_REPLACEMENT;
		d->left = 0;
		d->lo = 0x80;
		d->hi = 0xBF;
	}

	if (b < 0x80) {
		out[n++] = b;
	} else if (b >= 0xC2 && b <= 0xDF) {
		d->cp = b & 0x1Fu;
		d->left = 1;
	} else if (b >= 0xE0 && b <= 0xEF) {
		d->cp = b & 0x0Fu;
		d->left = 2;
		if (b == 0xE0) d->lo = 0xA0;      /* no overlong */
		else if (b == 0xED) d->hi = 0x9F; /* no surrogates */
	} else if (b >= 0xF0 && b <= 0xF4) {
		d->cp = b & 0x07u;
		d->left = 3;
		if (b == 0xF0) d->lo = 0x90;      /* no overlong */
		else if (b == 0xF4) d->hi = 0x8F; /* <= U+10FFFF */
	} else {
		out[n++] = AX_UTF8_REPLACEMENT;   /* 80..C1, F5..FF */
	}
	return n;
}

int ax_utf8_flush(struct ax_utf8 *d, uint32_t out[1])
{
	if (!d->left)
		return 0;
	out[0] = AX_UTF8_REPLACEMENT;
	ax_utf8_init(d);
	return 1;
}
