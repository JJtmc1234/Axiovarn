/* SPDX-License-Identifier: MIT */
/* Host test for ax/percpu.h: layout pins (compile-time) plus claim/of behaviour. The GS accessors and
 * ax_percpu_install() need ring 0 and are NOT run here (QEMU only). Host-tested, not QEMU-verified. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdarg.h>
#include <ax/percpu.h>

/* Hand-written expectations, not derived from the macros under test. */
_Static_assert(offsetof(struct ax_percpu, kstack_top) == 0, "gs:0 is hard-coded by syscall_entry");
_Static_assert(offsetof(struct ax_percpu, user_rsp) == 8, "gs:8 is hard-coded by syscall_entry");
_Static_assert(sizeof(struct ax_percpu) == 256, "size");

/* percpu.c is linked in: ax_percpu_array and ax_percpu_claim are the real ones. ax_percpu_install/installed need ring 0 and are not
 * called here. ax_panic is a stub that longjmps so panic cases can be checked without a signal. */
static jmp_buf pj; static int panicked; static char pmsg[128];
void ax_panic(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); vsnprintf(pmsg, sizeof pmsg, fmt, ap); va_end(ap);
	panicked = 1; longjmp(pj, 1);
}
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
	{
		/* claim: first slot is index 0; same lapic id again returns the same block; a different lapic id gets the next slot */
		struct ax_tss *t0 = (struct ax_tss *)0x1000, *t1 = (struct ax_tss *)0x2000;
		struct ax_percpu *a = ax_percpu_claim(7, 0), *a2, *b2, *c;
		CHECK(a == &ax_percpu_array[0] && a->cpu_index == 0 && a->lapic_id == 7 && a->self == a && a->tss == 0);
		CHECK(a->online == AX_CPU_CLAIMED);
		a2 = ax_percpu_claim(7, t0);                         /* same cpu: same block, missing tss filled in */
		CHECK(a2 == a && a->tss == t0);
		CHECK(ax_percpu_claim(7, t0) == a && ax_percpu_claim(7, 0) == a);   /* same tss, or no tss: still the same block */
		b2 = ax_percpu_claim(9, t1);
		CHECK(b2 == &ax_percpu_array[1] && b2->cpu_index == 1 && b2->lapic_id == 9 && b2->tss == t1);
		CHECK(ax_percpu_claim(9, 0) == b2 && ax_percpu_claim(7, 0) == a);
		panicked = 0;
		if (!setjmp(pj)) { ax_percpu_claim(7, t1); }         /* same cpu, DIFFERENT tss: panic */
		CHECK(panicked && strstr(pmsg, "different tss"));
		/* fill the table: AX_MAX_CPUS distinct lapic ids, then one more returns NULL and does not corrupt */
		for (uint32_t id = 100; ; id++) {
			c = ax_percpu_claim(id, 0);
			if (!c) break;
			CHECK(c->cpu_index < AX_MAX_CPUS);
		}
		CHECK(ax_percpu_claim(100000, 0) == NULL);
		CHECK(ax_percpu_claim(7, 0) == a);                   /* known cpus still found when the table is full */
	}
	{
		uint64_t b = (uint64_t)(uintptr_t)ax_percpu_array;
		CHECK(ax_percpu_slot_of_gs(b) == &ax_percpu_array[0]);
		CHECK(ax_percpu_slot_of_gs(b + 256 * 5) == &ax_percpu_array[5]);
		CHECK(ax_percpu_slot_of_gs(b + 256 * 5 + 64) == NULL);       /* inside a slot, not at its start */
		CHECK(ax_percpu_slot_of_gs(b + 256 * AX_MAX_CPUS) == NULL);  /* one past the array */
		CHECK(ax_percpu_slot_of_gs(b - 256) == NULL);                /* below it (wraps) */
		CHECK(ax_percpu_slot_of_gs(0) == NULL);
		CHECK(ax_percpu_slot_of_gs(0x00007f0000001000ULL) == NULL);
		CHECK(ax_percpu_slot_of_gs(0xffff800000001234ULL) == NULL);
	}
	_Static_assert(offsetof(struct ax_percpu, active_aspace) == 192, "active_aspace");
	printf("AXV-TEST %s percpu (host, layout pinned at compile time, GS accessors not run)\n", fails ? "FAIL" : "PASS");
	return fails != 0;
}
