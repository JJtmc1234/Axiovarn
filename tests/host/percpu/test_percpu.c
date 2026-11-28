/* SPDX-License-Identifier: MIT */
/* Host test for ax/percpu.h: layout pins (compile-time) plus claim/of behaviour. The GS accessors and
 * ax_percpu_install() need ring 0 and are NOT run here (QEMU only). Host-tested, not QEMU-verified. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include <ax/percpu.h>

/* Hand-written expectations, not derived from the macros under test. */
_Static_assert(offsetof(struct ax_percpu, kstack_top) == 0, "gs:0 is hard-coded by syscall_entry");
_Static_assert(offsetof(struct ax_percpu, user_rsp) == 8, "gs:8 is hard-coded by syscall_entry");
_Static_assert(sizeof(struct ax_percpu) == 256, "size");

struct ax_percpu ax_percpu_array[AX_MAX_CPUS];
static int fails;
#define CHECK(c) do { if (!(c)) { printf("AXV-TEST FAIL percpu %s\n", #c); fails++; } } while (0)

int main(void)
{
	CHECK(((uintptr_t)&ax_percpu_array[0] & 63) == 0);
	CHECK(((uintptr_t)&ax_percpu_array[1] & 63) == 0);
	CHECK(ax_percpu_of(0) == &ax_percpu_array[0]);
	CHECK(ax_percpu_of(AX_MAX_CPUS - 1) == &ax_percpu_array[AX_MAX_CPUS - 1]);
	CHECK(ax_percpu_of(AX_MAX_CPUS) == NULL);
	CHECK(ax_percpu_of(~0u) == NULL);
	printf("AXV-TEST %s percpu (host, layout pinned at compile time, GS accessors not run)\n", fails ? "FAIL" : "PASS");
	return fails != 0;
}
