/* SPDX-License-Identifier: MIT */
/* Host test for kernel/arch/x86_64/user_fault.h (CPL decision, vector routing, handled/not handled) and the weak default hook in
 * kernel/arch/x86_64/user_fault.c. Hand-written expectations, not derived from the header's tables. No signals, no core dumps. */
#include <stdio.h>
#include <stdint.h>
#include "../../../kernel/arch/x86_64/user_fault.h"

int ax_exception_user_fault_hook(struct ax_regs *frame, uint64_t vector, uint64_t err, uint64_t cr2);

static int fails;
#define CHECK(c) do { if (!(c)) { printf("AXV-TEST FAIL user_fault %s (line %d)\n", #c, __LINE__); fails++; } } while (0)

static int calls, last_ret = 1; static uint64_t l_vec, l_err, l_cr2;
static int stub_hook(struct ax_regs *f, uint64_t v, uint64_t e, uint64_t c) { (void)f; calls++; l_vec = v; l_err = e; l_cr2 = c; return last_ret; }
static int cr2_reads; static uint64_t rd_cr2(void) { cr2_reads++; return 0x500000; }

int main(void)
{
	/* CPL decision: exactly RPL 3, from the low two bits of CS; the real selectors are 0x08 (kernel code) and 0x23 (user code) */
	CHECK(ax_uf_cpl3(0x23)); CHECK(ax_uf_cpl3(0x1b)); CHECK(ax_uf_cpl3(3));
	CHECK(!ax_uf_cpl3(0x08)); CHECK(!ax_uf_cpl3(0)); CHECK(!ax_uf_cpl3(0x28));   /* 0x28 has bit 3 set, RPL 0 */
	CHECK(!ax_uf_cpl3(4)); CHECK(!ax_uf_cpl3(0x0c)); CHECK(!ax_uf_cpl3(1)); CHECK(!ax_uf_cpl3(2));   /* TI bit and partial RPL are not CPL 3 */
	CHECK(!ax_uf_cpl3(0x20));

	/* routing table over all 256 vectors, expectations spelled out */
	static const uint8_t routed[] = { 0, 1, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 16, 17, 19, 20, 21 };
	for (unsigned v = 0; v < 256; v++) {
		int want = 0;
		for (unsigned i = 0; i < sizeof routed; i++) if (routed[i] == v) want = 1;
		if (ax_uf_vector_routed(v) != want) { printf("AXV-TEST FAIL user_fault routed(%u)=%d want %d\n", v, ax_uf_vector_routed(v), want); fails++; }
	}
	CHECK(!ax_uf_vector_routed(2)); CHECK(!ax_uf_vector_routed(8)); CHECK(!ax_uf_vector_routed(18));   /* NMI, #DF, #MC never */
	CHECK(ax_uf_vector_routed(1) && ax_uf_vector_routed(3));      /* ring-3 #DB (TF) and #BP (int3) must not panic the kernel */
	CHECK(!ax_uf_vector_routed(0x100) && !ax_uf_vector_routed(0xffffffffffffffffULL));

	/* dispatch: CPL 0 never calls the hook, whatever the vector */
	calls = 0; last_ret = 1;
	for (unsigned v = 0; v < 32; v++) CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x08, v, 0) == 0);
	CHECK(calls == 0 && cr2_reads == 0);
	/* CPL 3, unrouted vectors: no call */
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 8, 0) == 0); CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 18, 0) == 0);
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 2, 0) == 0);
	for (unsigned v = 22; v < 40; v++) CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, v, 0) == 0);
	CHECK(calls == 0);
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 3, 0) == 1 && l_vec == 3); CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 1, 0) == 1 && l_vec == 1);
	calls = 0;
	/* CPL 3, routed: called with the vector, error code, cr2 only for #PF; handled -> 1 */
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 6, 0) == 1);
	CHECK(calls == 1 && l_vec == 6 && l_err == 0 && l_cr2 == 0 && cr2_reads == 0);
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 13, 0x10) == 1);
	CHECK(l_vec == 13 && l_err == 0x10 && l_cr2 == 0 && cr2_reads == 0);
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 14, 6) == 1);
	CHECK(l_vec == 14 && l_err == 6 && l_cr2 == 0x500000 && cr2_reads == 1);
	/* not handled (hook returns 0): the caller must go on to panic */
	last_ret = 0; calls = 0;
	CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 6, 0) == 0 && calls == 1);
	/* any nonzero return counts as handled */
	last_ret = -1; CHECK(ax_uf_dispatch(stub_hook, rd_cr2, 0, 0x23, 6, 0) == 1);

	/* the real weak default (user_fault.c, not overridden in this binary unless -DOVERRIDE): not handled */
#ifndef OVERRIDE
	CHECK(ax_exception_user_fault_hook(0, 6, 0, 0) == 0);
	CHECK(ax_uf_dispatch(ax_exception_user_fault_hook, rd_cr2, 0, 0x23, 6, 0) == 0);
#else
	CHECK(ax_exception_user_fault_hook(0, 6, 0, 0) == 42);   /* a strong definition wins over the weak one */
#endif
	if (fails) { printf("AXV-TEST FAIL user_fault (%d)\n", fails); return 1; }
	printf("AXV-TEST PASS user_fault (host)\n");
	return 0;
}
