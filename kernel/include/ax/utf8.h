/* SPDX-License-Identifier: GPL-3.0-only */
/* Streaming UTF-8 decoder. Pure C, freestanding (needs only stdint.h). */
#ifndef AX_UTF8_H
#define AX_UTF8_H
#include <stdint.h>

#define AX_UTF8_REPLACEMENT 0xFFFDu

struct ax_utf8 {
	uint32_t cp;     /* code point being assembled */
	uint8_t  left;   /* continuation bytes still expected (0 = idle) */
	uint8_t  lo, hi; /* allowed range of the NEXT continuation byte */
};

void ax_utf8_init(struct ax_utf8 *d);

/*
 * Feed one byte. Writes 0, 1 or 2 code points to out[] (caller provides
 * room for 2) and returns how many. Invalid input yields U+FFFD, one per
 * maximal invalid subpart (Unicode "best practice"). Rejects overlong
 * forms, surrogates, > U+10FFFF, and bytes C0, C1, F5..FF. An invalid
 * byte that interrupts a sequence is reprocessed, hence up to 2 outputs.
 */
int ax_utf8_feed(struct ax_utf8 *d, uint8_t b, uint32_t out[2]);

/* End of stream / timeout: emits U+FFFD if a sequence is truncated. Returns 0 or 1. */
int ax_utf8_flush(struct ax_utf8 *d, uint32_t out[1]);

#endif
