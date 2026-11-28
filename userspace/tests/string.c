/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
int main(void) {
	axv_begin("string");
	char b[32];
	AXV_CHECK("strlen", strlen("axiovarn") == 8 && strlen("") == 0);
	AXV_CHECK("strcmp", strcmp("a", "b") < 0 && strcmp("b", "a") > 0 && strcmp("x", "x") == 0);
	AXV_CHECK("strncmp", strncmp("abcX", "abcY", 3) == 0 && strncmp("abcX", "abcY", 4) != 0);
	strcpy(b, "foo"); strcat(b, "bar");
	AXV_CHECK("strcpy_strcat", !strcmp(b, "foobar"));
	AXV_CHECK("strchr", strchr("hello", 'l') && *strchr("hello", 'l') == 'l' && strchr("hello", 'z') == NULL);
	AXV_CHECK("strrchr", strrchr("hello", 'l') == strchr("hello", 'l') + 1);
	AXV_CHECK("strstr", !strcmp(strstr("axiovarn os", "varn"), "varn os") && !strstr("abc", "d"));
	memset(b, 'z', 8); AXV_CHECK("memset", b[0] == 'z' && b[7] == 'z');
	char s[8] = "abcdefg"; memmove(s + 1, s, 6);
	AXV_CHECK("memmove_overlap", !memcmp(s, "aabcdef", 7));
	AXV_CHECK("memcmp", memcmp("abc", "abd", 3) < 0 && memcmp("abc", "abc", 3) == 0);
	AXV_CHECK("toupper", toupper('a') == 'A' && tolower('Q') == 'q' && isdigit('7') && !isdigit('x'));
	AXV_CHECK("atoi_strtol", atoi("-123") == -123 && strtol("ff", NULL, 16) == 255 && strtol("0x10", NULL, 0) == 16);
	char *d = strdup("dup"); AXV_CHECK("strdup", d && !strcmp(d, "dup") && d != NULL); free(d);
	char t[] = "a,b,,c"; char *tok = strtok(t, ","); int n = 0; while (tok) { n++; tok = strtok(NULL, ","); }
	AXV_CHECK("strtok", n == 3);
	return axv_end();
}
