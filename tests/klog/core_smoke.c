/* SPDX-License-Identifier: MIT */
/* Host smoke test for kernel/log/klog_core.c. Host only, NOT run in QEMU. */
#include <stdio.h>
#include <string.h>
#include <ax/klog_core.h>
#include "nodump.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
	struct klog_record store[4], out;
	struct klog_ring r;
	char buf[512];
	char small[8];
	int n;
	u64 i;

	klog_ring_init(&r, store, 4);
	CHECK(klog_ring_first_seq(&r) == 1 && klog_ring_next_seq(&r) == 1);
	CHECK(klog_ring_read(&r, 1, &out) == KLOG_E_NOTYET);
	CHECK(klog_ring_get(&r, 0) == NULL);

	CHECK(klog_ring_push(&r, 100, 0, KLOG_INFO, "boot", "hello") == 1);
	n = klog_format_json(klog_ring_get(&r, 0), buf, sizeof buf);
	CHECK(strcmp(buf, "{\"v\":1,\"seq\":1,\"ts\":100,\"lvl\":\"info\",\"sub\":\"boot\",\"cpu\":0,\"msg\":\"hello\"}\n") == 0);
	CHECK(n == (int)strlen(buf));

	/* wrap: push 6 more -> 7 total, ring holds seq 4..7, dropped 3 */
	for (i = 2; i <= 7; i++)
		klog_ring_push(&r, i * 10, 1, KLOG_WARN, "x", "m");
	CHECK(r.count == 4 && r.dropped == 3);
	CHECK(klog_ring_first_seq(&r) == 4 && klog_ring_next_seq(&r) == 8);
	CHECK(klog_ring_get(&r, 0)->seq == 4 && klog_ring_get(&r, 3)->seq == 7);
	CHECK(klog_ring_read(&r, 3, &out) == KLOG_E_OVERWRITTEN);
	CHECK(klog_ring_read(&r, 8, &out) == KLOG_E_NOTYET);
	CHECK(klog_ring_read(&r, 5, &out) == KLOG_OK && out.seq == 5 && out.ts_ns == 50);
	CHECK(klog_ring_find_seq(&r, 1) == 0 && klog_ring_find_seq(&r, 6) == 2 && klog_ring_find_seq(&r, 99) == 4);

	/* escaping */
	klog_ring_push(&r, 1, 0, KLOG_ERR, "a\"b", "q\"\\\n\t\x01" "z");
	klog_format_json(klog_ring_get(&r, 3), buf, sizeof buf);
	CHECK(strstr(buf, "\"sub\":\"a_b\"") != NULL);
	CHECK(strstr(buf, "\"msg\":\"q\\\"\\\\\\n\\t\\u0001z\"") != NULL);
	CHECK(strchr(buf, '\n') == buf + strlen(buf) - 1); /* only the final newline is raw */

	/* invalid UTF-8 -> \u00XX, valid passes through */
	klog_ring_push(&r, 1, 0, KLOG_INFO, "", "\xff" "a" "\xc3\xa9" "\xc0\x80" "\xed\xa0\x80" "\xe2\x82");
	klog_format_json(klog_ring_get(&r, 3), buf, sizeof buf);
	CHECK(strstr(buf, "\"sub\":\"core\"") != NULL);
	CHECK(strstr(buf, "\"msg\":\"\\u00ffa\xc3\xa9\\u00c0\\u0080\\u00ed\\u00a0\\u0080\\u00e2\\u0082\"") != NULL);

	/* truncation of long fields */
	{
		char big[300];
		memset(big, 'a', sizeof big - 1);
		big[sizeof big - 1] = 0;
		klog_ring_push(&r, 1, 0, KLOG_DEBUG, big, big);
		CHECK(strlen(klog_ring_get(&r, 3)->msg) == KLOG_MSG_MAX - 1);
		CHECK(strlen(klog_ring_get(&r, 3)->subsys) == KLOG_SUBSYS_MAX - 1);
		CHECK(klog_ring_get(&r, 3)->flags & KLOG_F_TRUNC);
		klog_format_json(klog_ring_get(&r, 3), big, sizeof big);
		CHECK(strstr(big, "\",\"trunc\":true}\n") != NULL);
		/* exactly 127 bytes is not truncated */
		memset(big, 'b', KLOG_MSG_MAX - 1); big[KLOG_MSG_MAX - 1] = 0;
		klog_ring_push(&r, 1, 0, KLOG_INFO, "s", big);
		CHECK(!(klog_ring_get(&r, 3)->flags & KLOG_F_TRUNC));
		klog_ring_push(&r, 1, 0, KLOG_PANIC, "s", "dead");
		klog_format_json(klog_ring_get(&r, 3), big, sizeof big);
		CHECK(strstr(big, "\"lvl\":\"panic\"") && !strstr(big, "trunc"));
	}

	/* buffer too small, exact fit, NULL strings, bad level */
	CHECK(klog_format_json(klog_ring_get(&r, 0), small, sizeof small) == -1);
	n = klog_format_json(klog_ring_get(&r, 0), buf, sizeof buf);
	CHECK(klog_format_json(klog_ring_get(&r, 0), buf, (usize)n + 1) == n);
	CHECK(klog_format_json(klog_ring_get(&r, 0), buf, (usize)n) == -1);
	CHECK(klog_format_json(klog_ring_get(&r, 0), buf, 0) == -1);
	klog_ring_push(&r, 1, 0, 9, NULL, NULL);
	klog_format_json(klog_ring_get(&r, 3), buf, sizeof buf);
	CHECK(strstr(buf, "\"lvl\":\"unknown\"") && strstr(buf, "\"sub\":\"core\""));

	/* zero-capacity ring */
	klog_ring_init(&r, store, 0);
	CHECK(klog_ring_push(&r, 1, 0, 0, "a", "b") == 0);

	if (fails) { printf("%d FAILED\n", fails); return 1; }
	printf("klog core_smoke: all checks passed (host only, not QEMU)\n");
	return 0;
}
