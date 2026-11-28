/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
int main(void) {
	axv_begin("malloc_free");
	char *p = malloc(100);
	AXV_CHECK("alloc", p != NULL);
	memset(p, 0xA5, 100);
	int ok = 1; for (int i = 0; i < 100; i++) ok &= ((unsigned char)p[i] == 0xA5);
	AXV_CHECK("write_readback", ok);
	AXV_CHECK("align16", ((uintptr_t)p % 16) == 0);
	p = realloc(p, 10000);
	ok = p != NULL; for (int i = 0; ok && i < 100; i++) ok &= ((unsigned char)p[i] == 0xA5);
	AXV_CHECK("realloc_preserves", ok);
	free(p);
	unsigned char *z = calloc(4096, 1);
	ok = z != NULL; for (int i = 0; ok && i < 4096; i++) ok &= (z[i] == 0);
	AXV_CHECK("calloc_zero", ok);
	free(z);
	/* many allocations, distinct, non-overlapping content */
	enum { N = 256 }; char *a[N]; ok = 1;
	for (int i = 0; i < N; i++) { a[i] = malloc(64); if (!a[i]) { ok = 0; break; } memset(a[i], i, 64); }
	for (int i = 0; ok && i < N; i++) for (int j = 0; j < 64; j++) ok &= ((unsigned char)a[i][j] == (unsigned char)i);
	AXV_CHECK("many_distinct", ok);
	for (int i = 0; i < N; i++) free(a[i]);
	char *big = malloc(8u << 20);   /* large: forces mmap or brk growth */
	AXV_CHECK("large_8MiB", big != NULL);
	if (big) { big[0] = 1; big[(8u << 20) - 1] = 2; AXV_CHECK("large_touch", big[0] == 1 && big[(8u << 20) - 1] == 2); }
	free(big);
	volatile size_t huge = (size_t)1 << 62;
	/* volatile pointer: GCC otherwise deletes an unused malloc and assumes success */
	void *volatile hp = malloc(huge);
	AXV_CHECK("huge_fails", hp == NULL);
	return axv_end();
}
