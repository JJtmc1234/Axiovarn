/* SPDX-License-Identifier: MIT */
/* Host test for kernel/log/dmesg.c against L14-W02's ring. NOT run in QEMU. */
#include <stdio.h>
#include <string.h>
#include "../../klog/nodump.h"
#include <ax/dmesg.h>
#include <ax/syscall.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static struct klog_record store[4];
static struct klog_ring ring;

static void fill(int n)
{
	char m[32];

	klog_ring_init(&ring, store, 4);
	for (int i = 1; i <= n; i++) {
		snprintf(m, sizeof m, "msg%d", i);
		klog_ring_push(&ring, 1500000000ull * i + 123456000ull, 0, (u8)(i % 4), "sub", m);
	}
}

int main(void)
{
	struct ax_dmesg_cursor c;
	char b[256], tiny[8];
	long n;

	fill(3);			/* seq 1..3, levels 1,2,3 */
	ax_dmesg_open(&c, &ring, 0);
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b);
	CHECK(n > 0 && (size_t)n == strlen(b));
	CHECK(strcmp(b, "[    1.623456] <warn> sub: msg1\n") == 0);
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b) > 0);
	CHECK(strstr(b, "msg2"));
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b) > 0);
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b) == 0);
	/* new record shows up on a later call */
	klog_ring_push(&ring, 1, 0, KLOG_ERR, "k", "late");
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b);
	CHECK(n > 0 && strstr(b, "late"));

	/* level filter skips higher (less severe) levels */
	fill(3);
	ax_dmesg_open(&c, &ring, 0);
	n = ax_dmesg_read(&c, &ring, KLOG_WARN, AX_DMESG_JSONL, b, sizeof b);
	CHECK(n > 0 && strstr(b, "\"msg\":\"msg1\""));
	CHECK(ax_dmesg_read(&c, &ring, KLOG_WARN, AX_DMESG_JSONL, b, sizeof b) == 0);

	/* panic records (level 4) are never filtered out and print as panic */
	klog_ring_init(&ring, store, 4);
	klog_ring_push(&ring, 1, 0, KLOG_PANIC, "panic", "boom");
	ax_dmesg_open(&c, &ring, 0);
	n = ax_dmesg_read(&c, &ring, KLOG_ERR, AX_DMESG_PLAIN, b, sizeof b);
	CHECK(n > 0 && strstr(b, "<panic>") && strstr(b, "boom"));
	fill(3);
	ax_dmesg_open(&c, &ring, 0);

	/* since-seq */
	ax_dmesg_open(&c, &ring, 3);
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_JSONL, b, sizeof b);
	CHECK(n > 0 && strstr(b, "\"seq\":3,") && b[n - 1] == '\n');

	/* overrun: 4 slots, 10 pushed, reader at seq 1 loses 6 */
	fill(10);
	ax_dmesg_open(&c, &ring, 0);	/* oldest available = 7, not a drop */
	CHECK(c.next_seq == 7 && c.dropped == 0);
	c.next_seq = 1;
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_JSONL, b, sizeof b);
	CHECK(n > 0 && strstr(b, "\"seq\":7,") && c.dropped == 6);

	/* too small: -ERANGE, no advance, no partial line */
	ax_dmesg_open(&c, &ring, 0);
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, tiny, sizeof tiny);
	CHECK(n == -AX_ERANGE && tiny[0] == 0 && c.next_seq == 7);
	n = ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_JSONL, tiny, sizeof tiny);
	CHECK(n == -AX_ERANGE && c.next_seq == 7);

	/* bad args */
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, 9, b, sizeof b) == -AX_EINVAL);
	CHECK(ax_dmesg_read(&c, &ring, -1, AX_DMESG_PLAIN, b, sizeof b) == -AX_EINVAL);
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, 0) == -AX_EINVAL);

	/* empty ring */
	klog_ring_init(&ring, store, 4);
	ax_dmesg_open(&c, &ring, 0);
	CHECK(ax_dmesg_read(&c, &ring, KLOG_DEBUG, AX_DMESG_PLAIN, b, sizeof b) == 0);

	puts(fails ? "dmesg host test: FAILED" : "dmesg host test: all passed");
	return fails != 0;
}
