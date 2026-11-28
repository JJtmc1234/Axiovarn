/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
int main(void) {
	axv_begin("stdio");
	char buf[128]; volatile size_t tl = 4;
	AXV_CHECK("snprintf", snprintf(buf, sizeof buf, "%d-%s-%x", 42, "ab", 255) == 8 && !strcmp(buf, "42-ab-ff"));
	AXV_CHECK("snprintf_trunc", snprintf(buf, tl, "%s", "abcdef") == 6 && !strcmp(buf, "abc"));
	AXV_CHECK("sscanf", ({ int a = 0; char s[8] = ""; sscanf("17 xyz", "%d %7s", &a, s) == 2 && a == 17 && !strcmp(s, "xyz"); }));
	/* file roundtrip needs open/write/read/close/unlink and a writable fs.
	 * Not available in Axiovarn's first rootfs, so skipped there; host runs it. */
	const char *path = getenv("AXV_TMPFILE");
	if (!path) { AXV_SKIP("file_roundtrip"); }
	else {
		FILE *f = fopen(path, "w");
		int ok = f && fputs("line1\nline2\n", f) >= 0 && fclose(f) == 0;
		f = fopen(path, "r");
		char l1[16] = "", l2[16] = "";
		ok = ok && f && fgets(l1, sizeof l1, f) && fgets(l2, sizeof l2, f) && !fgets(l1 + 8, 4, f);
		ok = ok && !strcmp(l1, "line1\n") && !strcmp(l2, "line2\n");
		if (f) fclose(f);
		unlink(path);
		AXV_CHECK("file_roundtrip", ok);
	}
	AXV_CHECK("fprintf_stdout", fprintf(stdout, "%s", "") == 0);
	return axv_end();
}
