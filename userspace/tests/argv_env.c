/* SPDX-License-Identifier: MIT */
#include "axv_test.h"
#include <stdlib.h>
#include <string.h>
extern char **environ;
/* Run as: argv_env a b  with AXV_VAR=hello in the environment. */
int main(int argc, char **argv, char **envp) {
	axv_begin("argv_env");
	AXV_CHECK("argc", argc == 3);
	AXV_CHECK("argv0", argc > 0 && argv[0] && argv[0][0]);
	AXV_CHECK("argv1", argc > 1 && !strcmp(argv[1], "a"));
	AXV_CHECK("argv2", argc > 2 && !strcmp(argv[2], "b"));
	AXV_CHECK("argv_null", argv[argc] == NULL);
	AXV_CHECK("envp_is_environ", envp == environ);
	const char *v = getenv("AXV_VAR");
	AXV_CHECK("getenv", v && !strcmp(v, "hello"));
	AXV_CHECK("getenv_missing", getenv("AXV_NOPE_UNSET") == NULL);
	AXV_CHECK("setenv", setenv("AXV_NEW", "1", 1) == 0 && !strcmp(getenv("AXV_NEW"), "1"));
	return axv_end();
}
