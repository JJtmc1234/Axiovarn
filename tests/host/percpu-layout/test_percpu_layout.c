/* SPDX-License-Identifier: MIT */
/* L05-W08: scheduler-side layout check of struct ax_percpu. The real check is compile time (percpu_layout_asserts.h); this program only
 * exists so a successful compile is reported as an AXV-TEST line. If the header has the wrong layout this file does not compile and
 * run.sh reports FAIL; it never prints PASS without having compiled the asserts. Also re-checks every offset/size at run time. */
#include <stdio.h>
#include "percpu_layout_asserts.h"

int main(void)
{
	int bad = 0, n = 0;
#define CHK(m, off, sz) \
	do { n++; \
	     if (offsetof(struct ax_percpu, m) != (size_t)(off) || sizeof(((struct ax_percpu *)0)->m) != (size_t)(sz)) { \
	         printf("AXV-TEST FAIL percpu_layout.%s (offset %zu size %zu, wanted %d/%d)\n", #m, \
	                offsetof(struct ax_percpu, m), sizeof(((struct ax_percpu *)0)->m), (int)(off), (int)(sz)); bad++; } } while (0);
	AXV_PL_FIELDS(CHK)
#undef CHK
	if (sizeof(struct ax_percpu) != 256) { printf("AXV-TEST FAIL percpu_layout.size\n"); bad++; }
	if (!bad) printf("AXV-TEST PASS percpu_layout.sched-fields (%d fields, size %zu, rq_lock.lock %zu B, spinlock %zu B)\n",
	                 n, sizeof(struct ax_percpu), sizeof(((struct ax_percpu *)0)->rq_lock.lock), sizeof(struct ax_spinlock));
	return bad ? 1 : 0;
}
