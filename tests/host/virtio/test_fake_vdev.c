/* SPDX-License-Identifier: MIT */
/* Self-test of the fake device using hand-built rings (no driver code involved).
 * Proves the fake reads avail / writes used per the spec layout. HOST-TESTED. */
#include "fake_vdev.h"
#include "../dma/fake_phys.h"
#include <stdio.h>
#include <unistd.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("AXV-TEST fake_vdev: FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
	fake_phys_no_core();
	fake_phys_reset(0x100000, 64);
	/* rings in fake memory at fixed phys: desc 0x110000, avail 0x111000, used 0x112000 */
	uint64_t pd = 0x110000, pa = 0x111000, pu = 0x112000, buf = 0x113000;
	for (uint64_t p = pd; p <= buf; p += 0x1000) CHECK(fake_phys_phys_to_host(p) != NULL);
	struct { uint64_t a; uint32_t l; uint16_t f, n; } *d = fake_phys_phys_to_host(pd);
	uint16_t *av = fake_phys_phys_to_host(pa);       /* flags, idx, ring[] */
	struct { uint16_t fl, idx; struct { uint32_t id, len; } r[8]; } *u = fake_phys_phys_to_host(pu);
	memset(u, 0, sizeof *u);
	struct fvd v; fvd_attach(&v, 8, pd, pa, pu);
	CHECK(fvd_pending(&v) == 0);
	/* chain 2 -> 5: one readable 16 B, one writable 32 B */
	d[2].a = buf; d[2].l = 16; d[2].f = 1; d[2].n = 5;
	d[5].a = buf + 64; d[5].l = 32; d[5].f = 2; d[5].n = 0;
	av[2 + 0] = 2; av[1] = 1;                          /* ring[0] = 2, idx = 1 */
	CHECK(fvd_pending(&v) == 1);
	struct fvd_req r;
	CHECK(fvd_take(&v, &r) == 0);
	CHECK(r.head == 2 && r.ndesc == 2 && r.nreadable == 1 && r.nwritable == 1);
	CHECK(r.readable_bytes == 16 && r.writable_bytes == 32 && r.chain_ok);
	CHECK(fvd_take(&v, &r) == -1);
	fvd_write_buf(&r, 1, "hi", 2);
	CHECK(memcmp((char *)fake_phys_phys_to_host(buf + 64), "hi", 2) == 0);
	struct fvd_req r2; fvd_attach(&v, 8, pd, pa, pu); v.last_avail = 0; fvd_take(&v, &r2);
	fvd_complete(&v, &r2, 2);
	CHECK(u->idx == 1 && u->r[0].id == 2 && u->r[0].len == 2);
	fvd_push_raw(&v, 999, 0xffffffffu);                 /* corrupt on purpose */
	CHECK(u->idx == 2 && u->r[1].id == 999 && u->r[1].len == 0xffffffffu);
	fvd_set_no_notify(&v, 1); CHECK(u->fl == 1);
	fvd_set_no_notify(&v, 0); CHECK(u->fl == 0);
	/* loop in a chain is detected */
	d[3].a = buf; d[3].l = 1; d[3].f = 1; d[3].n = 3;
	av[2 + 1] = 3; av[1] = 2;
	CHECK(fvd_take(&v, &r) == 0 && r.head == 3 && !r.chain_ok);
	printf("AXV-TEST fake_vdev: %s\n", fails ? "FAIL" : "PASS");
	fflush(stdout);
	_exit(fails ? 1 : 0);
}
