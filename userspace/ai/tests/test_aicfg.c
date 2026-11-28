/* SPDX-License-Identifier: MIT */
/* test_aicfg.c: unit tests for aicfg.c. HOST-TESTED only, never run inside Axiovarn or QEMU. */
#include "aicfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int pass, fail;

static void check(const char *name, int ok)
{
	printf("HOST-TESTED %s: %s\n", ok ? "ok  " : "FAIL", name);
	if (ok)
		pass++;
	else
		fail++;
}

static int parse(const char *s, int off, ai_mode want)
{
	ai_mode m = AI_UNSET;
	return aicfg_parse_mode(s, off, &m) == 0 && m == want;
}

static int bad(const char *s, int off)
{
	ai_mode m = AI_UNSET;
	return aicfg_parse_mode(s, off, &m) == -1;
}

static const char *tmpdir(void)
{
	const char *t = getenv("TMPDIR");
	return t && *t ? t : "/tmp";
}

static int file_mode(const char *content, size_t len, int create, ai_mode *out, int *rc)
{
	char path[512];
	FILE *f;

	snprintf(path, sizeof path, "%s/test_aicfg.%ld.tmp", tmpdir(), (long)rand());
	if (create) {
		f = fopen(path, "w");
		if (!f)
			return -1;
		if (len)
			fwrite(content, 1, len, f);
		fclose(f);
	}
	*rc = aicfg_read_mode_file(path, out);
	if (create)
		remove(path);
	return 0;
}

static int rfile(const char *content, int want_rc, ai_mode want)
{
	ai_mode m = AI_UNSET;
	int rc = 0;

	if (file_mode(content, strlen(content), 1, &m, &rc) != 0)
		return 0;
	return rc == want_rc && (want_rc != 0 || m == want);
}

static aicfg_layers L(ai_mode cmd, ai_mode ceil, ai_mode user)
{
	aicfg_layers l = { cmd, ceil, user };
	return l;
}

int main(void)
{
	ai_mode m = AI_UNSET;
	int rc;
	aicfg_layers l;

	srand((unsigned)(size_t)&m);

	/* names */
	check("name disabled", strcmp(aicfg_mode_name(AI_DISABLED), "disabled") == 0);
	check("name assistant", strcmp(aicfg_mode_name(AI_ASSISTANT), "assistant") == 0);
	check("name integrated", strcmp(aicfg_mode_name(AI_INTEGRATED), "integrated") == 0);
	check("name autonomous", strcmp(aicfg_mode_name(AI_AUTONOMOUS), "autonomous") == 0);
	check("name unset", strcmp(aicfg_mode_name(AI_UNSET), "unset") == 0);

	/* parse words */
	check("parse disabled", parse("disabled", 0, AI_DISABLED));
	check("parse assistant", parse("assistant", 0, AI_ASSISTANT));
	check("parse integrated", parse("integrated", 0, AI_INTEGRATED));
	check("parse autonomous", parse("autonomous", 0, AI_AUTONOMOUS));

	/* whitespace */
	check("ws leading and trailing", parse("  \t assistant \n", 0, AI_ASSISTANT));
	check("ws trailing newline", parse("integrated\n", 0, AI_INTEGRATED));
	check("ws crlf", parse("disabled\r\n", 0, AI_DISABLED));
	check("ws inside rejected", bad("assis tant", 0));
	check("empty rejected", bad("", 0));
	check("only whitespace rejected", bad(" \t\n", 0));

	/* uppercase and junk rejected */
	check("uppercase Disabled rejected", bad("Disabled", 0));
	check("uppercase ASSISTANT rejected", bad("ASSISTANT", 0));
	check("mixed Integrated rejected", bad("Integrated", 0));
	check("prefix rejected", bad("assist", 0));
	check("suffix rejected", bad("assistants", 0));
	check("two words rejected", bad("assistant integrated", 0));
	check("NULL string rejected", aicfg_parse_mode(NULL, 0, &m) == -1);

	/* off alias only when allowed */
	check("off rejected by default", bad("off", 0));
	check("off allowed -> disabled", parse("off", 1, AI_DISABLED));
	check("off allowed with ws", parse(" off\n", 1, AI_DISABLED));
	check("OFF uppercase rejected even if allowed", bad("OFF", 1));
	check("allow_off does not break words", parse("assistant", 1, AI_ASSISTANT));

	/* min with UNSET */
	check("min unset,unset", aicfg_min(AI_UNSET, AI_UNSET) == AI_UNSET);
	check("min unset,assistant", aicfg_min(AI_UNSET, AI_ASSISTANT) == AI_ASSISTANT);
	check("min assistant,unset", aicfg_min(AI_ASSISTANT, AI_UNSET) == AI_ASSISTANT);
	check("min unset,disabled", aicfg_min(AI_UNSET, AI_DISABLED) == AI_DISABLED);
	check("min integrated,assistant", aicfg_min(AI_INTEGRATED, AI_ASSISTANT) == AI_ASSISTANT);
	check("min disabled,autonomous", aicfg_min(AI_DISABLED, AI_AUTONOMOUS) == AI_DISABLED);

	/* mode files */
	check("file ok with newline", rfile("integrated\n", 0, AI_INTEGRATED));
	check("file ok no newline", rfile("assistant", 0, AI_ASSISTANT));
	check("file empty is -1", rfile("", -1, AI_UNSET));
	check("file whitespace only is -1", rfile("\n\n", -1, AI_UNSET));
	check("file invalid is -1", rfile("bogus\n", -1, AI_UNSET));
	check("file uppercase is -1", rfile("Assistant\n", -1, AI_UNSET));
	check("file off is -1 (alias is cmdline only)", rfile("off\n", -1, AI_UNSET));
	check("file two words is -1", rfile("assistant\nintegrated\n", -1, AI_UNSET));
	{
		char nul[] = { 'a', 's', 's', 'i', 's', 't', 'a', 'n', 't', '\0', 'x' };
		rc = 0;
		check("file with embedded NUL is -1",
		      file_mode(nul, sizeof nul, 1, &m, &rc) == 0 && rc == -1);
	}
	{
		char path[512];
		snprintf(path, sizeof path, "%s/test_aicfg.does-not-exist.%ld", tmpdir(), (long)rand());
		check("file missing is -1", aicfg_read_mode_file(path, &m) == -1);
		check("file NULL path is -1", aicfg_read_mode_file(NULL, &m) == -1);
		check("file is a directory is -1", aicfg_read_mode_file(tmpdir(), &m) == -1);
	}

	/* ceiling fail closed: -1 means the caller uses disabled; effective must be disabled */
	l = L(AI_UNSET, AI_DISABLED, AI_UNSET);
	check("missing ceiling (disabled) -> effective disabled", aicfg_effective(&l) == AI_DISABLED);
	l = L(AI_UNSET, AI_UNSET, AI_UNSET);
	check("ceiling UNSET treated as disabled", aicfg_effective(&l) == AI_DISABLED);
	l = L(AI_AUTONOMOUS, AI_UNSET, AI_AUTONOMOUS);
	check("ceiling UNSET beats permissive layers", aicfg_effective(&l) == AI_DISABLED);

	/* cmdline */
	check("cmdline absent -> UNSET", aicfg_cmdline_mode("root=/dev/vda quiet") == AI_UNSET);
	check("cmdline NULL -> UNSET", aicfg_cmdline_mode(NULL) == AI_UNSET);
	check("cmdline empty -> UNSET", aicfg_cmdline_mode("") == AI_UNSET);
	check("cmdline ai=assistant", aicfg_cmdline_mode("quiet ai=assistant splash") == AI_ASSISTANT);
	check("cmdline ai=off -> disabled", aicfg_cmdline_mode("ai=off") == AI_DISABLED);
	check("cmdline ai=disabled", aicfg_cmdline_mode("ai=disabled") == AI_DISABLED);
	check("cmdline trailing newline", aicfg_cmdline_mode("quiet ai=integrated\n") == AI_INTEGRATED);
	check("cmdline last wins", aicfg_cmdline_mode("ai=assistant ai=integrated") == AI_INTEGRATED);
	check("cmdline last wins (lower)", aicfg_cmdline_mode("ai=integrated ai=assistant") == AI_ASSISTANT);
	check("cmdline last invalid beats earlier valid", aicfg_cmdline_mode("ai=integrated ai=bogus") == AI_DISABLED);
	check("cmdline last valid beats earlier invalid", aicfg_cmdline_mode("ai=bogus ai=assistant") == AI_ASSISTANT);
	check("cmdline invalid value -> disabled", aicfg_cmdline_mode("ai=bogus") == AI_DISABLED);
	check("cmdline empty value -> disabled", aicfg_cmdline_mode("ai= quiet") == AI_DISABLED);
	check("cmdline uppercase value -> disabled", aicfg_cmdline_mode("ai=Assistant") == AI_DISABLED);
	check("cmdline AI= uppercase key ignored", aicfg_cmdline_mode("AI=assistant") == AI_UNSET);
	check("cmdline xai= not a match", aicfg_cmdline_mode("xai=assistant") == AI_UNSET);
	check("cmdline ai without = not a match", aicfg_cmdline_mode("ai") == AI_UNSET);
	check("cmdline tabs separate tokens", aicfg_cmdline_mode("quiet\tai=assistant") == AI_ASSISTANT);
	check("cmdline ai=off in middle", aicfg_cmdline_mode("a ai=off b") == AI_DISABLED);
	check("cmdline long value -> disabled", aicfg_cmdline_mode("ai=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == AI_DISABLED);

	/* effective: min of layers, cap at integrated */
	l = L(AI_UNSET, AI_ASSISTANT, AI_UNSET);
	check("effective ceiling only", aicfg_effective(&l) == AI_ASSISTANT);
	l = L(AI_DISABLED, AI_INTEGRATED, AI_UNSET);
	check("effective cmdline lowers", aicfg_effective(&l) == AI_DISABLED);
	l = L(AI_UNSET, AI_INTEGRATED, AI_ASSISTANT);
	check("effective user lowers", aicfg_effective(&l) == AI_ASSISTANT);
	l = L(AI_INTEGRATED, AI_ASSISTANT, AI_INTEGRATED);
	check("effective cannot raise above ceiling", aicfg_effective(&l) == AI_ASSISTANT);
	l = L(AI_UNSET, AI_AUTONOMOUS, AI_UNSET);
	check("autonomous ceiling capped at integrated", aicfg_effective(&l) == AI_INTEGRATED);
	l = L(AI_AUTONOMOUS, AI_AUTONOMOUS, AI_AUTONOMOUS);
	check("all autonomous capped at integrated", aicfg_effective(&l) == AI_INTEGRATED);
	l = L(AI_UNSET, AI_INTEGRATED, AI_UNSET);
	check("integrated stays integrated", aicfg_effective(&l) == AI_INTEGRATED);
	l = L(AI_ASSISTANT, AI_AUTONOMOUS, AI_INTEGRATED);
	check("min of all three", aicfg_effective(&l) == AI_ASSISTANT);
	check("effective NULL -> disabled", aicfg_effective(NULL) == AI_DISABLED);

	printf("HOST-TESTED summary: %d passed, %d failed\n", pass, fail);
	printf("%s\n", fail == 0 ? "PASS" : "FAIL");
	return fail == 0 ? 0 : 1;
}
