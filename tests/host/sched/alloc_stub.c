/* SPDX-License-Identifier: MIT */
/* Test-only ax_alloc stub (host). Never part of the kernel build: kernel/Makefile.inc
 * globs every .c under kernel/, so this directory must be excluded from that glob. */
#include <stdlib.h>
#include <ax/alloc.h>
static long live;
void *ax_alloc(size_t n) { void *p = calloc(1, n); if (p) live++; return p; }
void ax_free(void *p) { if (p) { free(p); live--; } }
long stub_live_allocs(void) { return live; }
