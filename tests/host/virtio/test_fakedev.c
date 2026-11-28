/* SPDX-License-Identifier: MIT */
/* Self-check of the fake virtio device (a fake that is wrong makes every test above it wrong).
 * Each case has a negative control: a broken device the check must catch. */
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#include "fakedev.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("AXV-TEST FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* Not dumpable before main (a wrapper's prctl would be reset by execve), no core file either. */
__attribute__((constructor)) static void no_core(void)
{
	struct rlimit rl = {0, 0};
	prctl(PR_SET_DUMPABLE, 0);
	setrlimit(RLIMIT_CORE, &rl);
}

int main(void)
{
	struct fakedev d;

	fd_init(&d, FD_VIRTIO_F_VERSION_1 | 0x5, 2);
	fd_set_queue(&d, 0, 256, 0);
	fd_set_queue(&d, 1, 0, 1);
	/* 64-bit feature bits through the two selector windows */
	fd_write(&d, FD_REG_COMMON, FD_DFSEL, 4, 0);
	CHECK(fd_read(&d, FD_REG_COMMON, FD_DF, 4) == 0x5);
	fd_write(&d, FD_REG_COMMON, FD_DFSEL, 4, 1);
	CHECK(fd_read(&d, FD_REG_COMMON, FD_DF, 4) == 1);
	/* driver features assemble from two halves */
	fd_write(&d, FD_REG_COMMON, FD_GFSEL, 4, 1); fd_write(&d, FD_REG_COMMON, FD_GF, 4, 1);
	fd_write(&d, FD_REG_COMMON, FD_GFSEL, 4, 0); fd_write(&d, FD_REG_COMMON, FD_GF, 4, 5);
	CHECK(d.driver_feat == (FD_VIRTIO_F_VERSION_1 | 5));
	/* queue select, size, unavailable queue */
	fd_write(&d, FD_REG_COMMON, FD_QSEL, 2, 0);
	CHECK(fd_read(&d, FD_REG_COMMON, FD_QSIZE, 2) == 256);
	fd_write(&d, FD_REG_COMMON, FD_QSEL, 2, 1);
	CHECK(fd_read(&d, FD_REG_COMMON, FD_QSIZE, 2) == 0);
	fd_write(&d, FD_REG_COMMON, FD_QSEL, 2, 0);
	fd_write(&d, FD_REG_COMMON, FD_QDESC, 8, 0x1000);
	CHECK(d.q[0].desc == 0x1000);
	/* the same field written as two 4-byte halves, low first */
	fd_write(&d, FD_REG_COMMON, FD_QDESC, 4, 0xdeadb000u);
	fd_write(&d, FD_REG_COMMON, FD_QDESC + 4, 4, 0x1);
	CHECK(d.q[0].desc == 0x1deadb000ull);
	CHECK(fd_read(&d, FD_REG_COMMON, FD_QDESC + 4, 4) == 1);
	d.bad_access = 0;
	fd_write(&d, FD_REG_COMMON, FD_QDESC + 2, 2, 7);   /* odd width into a 64-bit field is rejected */
	CHECK(d.bad_access == 1 && d.q[0].desc == 0x1deadb000ull);
	/* status: accepted, logged in order, reset clears */
	fd_write(&d, FD_REG_COMMON, FD_STATUS, 1, FD_ST_ACK);
	fd_write(&d, FD_REG_COMMON, FD_STATUS, 1, FD_ST_ACK | FD_ST_DRIVER | FD_ST_FEATOK);
	CHECK(d.status & FD_ST_FEATOK);
	CHECK(d.status_log_n == 2 && d.status_log[0] == FD_ST_ACK);
	fd_write(&d, FD_REG_COMMON, FD_STATUS, 1, 0);
	CHECK(d.status == 0 && d.q[0].desc == 0 && d.driver_feat == 0);
	/* wrong width is counted, not silently accepted */
	d.bad_access = 0;
	(void)fd_read(&d, FD_REG_COMMON, FD_STATUS, 4);
	CHECK(d.bad_access == 1);

	/* negative controls: the knobs must change behaviour, else the knobs are fiction */
	d.knob_no_features_ok = 1;
	fd_write(&d, FD_REG_COMMON, FD_STATUS, 1, FD_ST_ACK | FD_ST_DRIVER | FD_ST_FEATOK);
	CHECK(!(d.status & FD_ST_FEATOK));
	d.knob_reset_never_acks = 1;
	fd_write(&d, FD_REG_COMMON, FD_STATUS, 1, 0);
	CHECK(d.status != 0);
	d.knob_cfg_changes = 1;
	{ uint8_t g = d.cfg_gen; (void)fd_read(&d, FD_REG_DEVICE, 0, 4); CHECK(d.cfg_gen != g); }
	/* device cfg bounds */
	d.bad_access = 0;
	(void)fd_read(&d, FD_REG_DEVICE, FD_DEVCFG_LEN - 2, 4);
	CHECK(d.bad_access == 1);

	printf("AXV-TEST fakedev: %d checks, %d failed\n", checks, fails);
	printf(fails ? "AXV-TEST RESULT FAIL\n" : "AXV-TEST RESULT PASS\n");
	fflush(stdout);
	_exit(fails != 0);
}
