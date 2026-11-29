/* SPDX-License-Identifier: GPL-3.0-only */
/* panic_addr.h - hardened rendering of address-like values in the exception/panic output (T034/T042 follow-up, L04-W03).
 * Pure: stdint only, no kernel state, so a host test can include it (tests/host/panic_addr). Design: docs/panic-hardening-design.md.
 *
 * Rules (the caller passes the image bounds [kstart, kend)):
 *   AX_PA_VALUE  inside the image          -> "kimg+0x<offset hex, no leading zeros>"
 *                kernel half, not in image -> "<kaddr>"        (>= 0xffff800000000000: HHDM, heap, stacks, MMIO, percpu data)
 *                anything else             -> 16 hex digits, as today (user half, small integers, non-canonical values)
 *   AX_PA_PHYS   a physical address (CR3)  -> "<phys>"
 * With `with0x` the raw form gets a leading "0x" (used inside panic message text; register lines keep today's bare 16 digits).
 * Whether hardening is ON is decided by the caller (AX_PANIC_HARD in exception.c): this header is only the mapping. */
#ifndef AX_PANIC_ADDR_H
#define AX_PANIC_ADDR_H

#include <stdint.h>
#include <stddef.h>

#define AX_PA_KERNEL_HALF 0xFFFF800000000000ull

enum ax_pa_kind { AX_PA_VALUE = 0, AX_PA_PHYS = 1 };

typedef void (*ax_pa_sink_fn)(void *ctx, char c);

static inline void ax_pa_str(ax_pa_sink_fn put, void *ctx, const char *s)
{
	for (; *s; s++)
		put(ctx, *s);
}

static inline void ax_pa_hex(ax_pa_sink_fn put, void *ctx, uint64_t v, int digits)
{
	for (int i = digits - 1; i >= 0; i--)
		put(ctx, "0123456789abcdef"[(v >> (i * 4)) & 0xf]);
}

static inline void ax_pa_put(ax_pa_sink_fn put, void *ctx, uint64_t v, enum ax_pa_kind kind, uint64_t kstart, uint64_t kend,
			     int with0x)
{
	if (kind == AX_PA_PHYS) {
		ax_pa_str(put, ctx, "<phys>");
		return;
	}
	if (v >= kstart && v < kend) {
		uint64_t off = v - kstart;
		int n = 1;

		ax_pa_str(put, ctx, "kimg+0x");
		while (n < 16 && (off >> (4 * n)))
			n++;
		ax_pa_hex(put, ctx, off, n);
		return;
	}
	if (v >= AX_PA_KERNEL_HALF) {
		ax_pa_str(put, ctx, "<kaddr>");
		return;
	}
	if (with0x)
		ax_pa_str(put, ctx, "0x");
	ax_pa_hex(put, ctx, v, 16);
}

/* Render into buf (NUL terminated, truncated to cap). For text handed to ax_panic("... %s"). Longest output: "0x" + 16 digits = 18 chars + NUL. */
struct ax_pa_buf { char *p; size_t left; };

static inline void ax_pa_buf_put(void *ctx, char c)
{
	struct ax_pa_buf *b = (struct ax_pa_buf *)ctx;

	if (b->left > 1) {
		*b->p++ = c;
		b->left--;
	}
}

static inline void ax_pa_render(char *buf, size_t cap, uint64_t v, enum ax_pa_kind kind, uint64_t kstart, uint64_t kend, int with0x)
{
	struct ax_pa_buf b = { buf, cap };

	if (!cap)
		return;
	ax_pa_put(ax_pa_buf_put, &b, v, kind, kstart, kend, with0x);
	*b.p = 0;
}

#endif
