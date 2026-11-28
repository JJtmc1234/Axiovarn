/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <unistd.h>
#include <string.h>
int main(void) {
	axv_begin("hello");
	const char m[] = "hello, axiovarn\n";
	ssize_t n = write(1, m, sizeof m - 1);
	AXV_CHECK("write_count", n == (ssize_t)(sizeof m - 1));
	AXV_CHECK("printf_count", snprintf(NULL, 0, "x") == 1);
	return axv_end();
}
