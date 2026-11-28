/* SPDX-License-Identifier: MIT */
/* Host test for userspace/dmesg/jfmt.c. NOT run in QEMU. */
#include <stdio.h>
#include <string.h>
#include "../../klog/nodump.h"
#include "../../../userspace/dmesg/jfmt.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
	struct jrec r;
	char b[600];

	CHECK(jfmt_parse("{\"v\":1,\"seq\":42,\"ts\":12345678000,\"lvl\":\"warn\",\"sub\":\"boot\",\"cpu\":0,\"msg\":\"hi\"}\n", &r) == 0);
	CHECK(r.seq == 42 && r.lvl == 1 && r.v == 1 && !strcmp(r.sub, "boot"));
	CHECK(jfmt_text(&r, 1, b, sizeof b) > 0);
	CHECK(!strcmp(b, "[   12.345678] <warn> boot: hi\n"));
	CHECK(jfmt_text(&r, 0, b, sizeof b) > 0 && !strcmp(b, "<warn> boot: hi\n"));
	CHECK(jfmt_text(&r, 1, b, 8) == -1 && b[0] == 0);

	/* escapes round trip */
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\",\"msg\":\"a\\\"b\\\\c\\nd\\t\\u0001\"}", &r) == 0);
	CHECK(!strcmp(r.msg, "a\"b\\c\nd\t\x01") && r.sub[0] == 0);
	jfmt_text(&r, 0, b, sizeof b);
	CHECK(!strcmp(b, "<err> a\"b\\c\nd\t\x01\n"));

	/* unknown fields ignored, panic tolerated, trunc ignored */
	CHECK(jfmt_parse("{\"v\":1,\"seq\":5,\"extra\":\"x\",\"n\":7,\"b\":true,\"lvl\":\"panic\",\"msg\":\"m\",\"trunc\":true}", &r) == 0 && r.lvl == 4);
	jfmt_text(&r, 0, b, sizeof b);
	CHECK(!strcmp(b, "<panic> m\n"));

	/* malformed input is rejected, never crashes */
	CHECK(jfmt_parse("", &r) == -1);
	CHECK(jfmt_parse("garbage", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\"}", &r) == -1);		/* no msg */
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"loud\",\"msg\":\"x\"}", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\",\"msg\":\"unterminated}", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":99999999999999999999999,\"lvl\":\"err\",\"msg\":\"x\"}", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\",\"msg\":\"x\"} trailing", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\",\"msg\":\"\\u0100\"}", &r) == -1);
	CHECK(jfmt_parse("{\"seq\":1,\"lvl\":\"err\",\"msg\":\"\\q\"}", &r) == -1);

	/* levels */
	CHECK(jfmt_level("err") == 0 && jfmt_level("debug") == 3 && jfmt_level("2") == 2);
	CHECK(jfmt_level("4") == -1 && jfmt_level("") == -1 && jfmt_level(NULL) == -1);

	puts(fails ? "jfmt host test: FAILED" : "jfmt host test: all passed");
	return fails != 0;
}
