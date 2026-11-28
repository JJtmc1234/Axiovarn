/* SPDX-License-Identifier: GPL-3.0-only */
/* Minimal kernel debug shell. Parsing and commands are pure C and host testable. */
#include <ax/shell.h>

static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static int seq(const char *a, const char *b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

void ax_shell_puts(struct ax_shell *sh, const char *s)
{
	if (sh->env && sh->env->write)
		sh->env->write(sh->env->ctx, s, slen(s));
}

void ax_shell_putu(struct ax_shell *sh, unsigned long long v)
{
	char buf[24];
	int i = sizeof buf;
	buf[--i] = 0;
	do { buf[--i] = (char)('0' + (int)(v % 10)); v /= 10; } while (v);
	ax_shell_puts(sh, &buf[i]);
}

int ax_shell_parse(char *line, char **argv, int max)
{
	int argc = 0;
	char *r = line, *w = line;

	for (;;) {
		while (*r == ' ' || *r == '\t') r++;
		if (!*r) break;
		if (argc >= max) return -1;
		argv[argc++] = w;
		while (*r && *r != ' ' && *r != '\t') {
			if (*r == '\'') {
				r++;
				while (*r && *r != '\'') *w++ = *r++;
				if (!*r) return -1;
				r++;
			} else if (*r == '"') {
				r++;
				while (*r && *r != '"') {
					if (*r == '\\' && (r[1] == '"' || r[1] == '\\')) r++;
					*w++ = *r++;
				}
				if (!*r) return -1;
				r++;
			} else if (*r == '\\') {
				r++;
				if (!*r) return -1;
				*w++ = *r++;
			} else {
				*w++ = *r++;
			}
		}
		/* r may equal w+0 only when token was empty quotes; terminate safely */
		if (*r) r++;
		*w++ = 0;
	}
	return argc;
}

static int cmd_help(struct ax_shell *sh, int argc, char **argv);

static int cmd_echo(struct ax_shell *sh, int argc, char **argv)
{
	int i = 1;
	int nl = 1;
	if (argc > 1 && seq(argv[1], "-n")) { nl = 0; i = 2; }
	for (; i < argc; i++) {
		ax_shell_puts(sh, argv[i]);
		if (i + 1 < argc) ax_shell_puts(sh, " ");
	}
	if (nl) ax_shell_puts(sh, "\r\n");
	return 0;
}

static int cmd_clear(struct ax_shell *sh, int argc, char **argv)
{
	(void)argc; (void)argv;
	if (sh->env->clear)
		sh->env->clear(sh->env->ctx);
	else
		ax_shell_puts(sh, "\x1b[2J\x1b[H"); /* ANSI fallback, W06 parser */
	return 0;
}

static int cmd_version(struct ax_shell *sh, int argc, char **argv)
{
	(void)argc; (void)argv;
	ax_shell_puts(sh, AX_VERSION_STRING "\r\n");
	return 0;
}

static int cmd_uptime(struct ax_shell *sh, int argc, char **argv)
{
	unsigned long long ms;
	(void)argc; (void)argv;
	if (!sh->env->uptime_ms || sh->env->uptime_ms(sh->env->ctx, &ms) < 0) {
		ax_shell_puts(sh, "uptime: unavailable (no timer yet)\r\n");
		return 1;
	}
	ax_shell_putu(sh, ms / 1000);
	ax_shell_puts(sh, ".");
	ax_shell_putu(sh, (ms % 1000) / 100);
	ax_shell_puts(sh, " s\r\n");
	return 0;
}

static const struct ax_shell_cmd cmds[] = {
	{ "help",    "list commands",           cmd_help },
	{ "echo",    "echo [-n] args...",       cmd_echo },
	{ "clear",   "clear the screen",        cmd_clear },
	{ "version", "print kernel version",    cmd_version },
	{ "uptime",  "time since boot (stub)",  cmd_uptime },
};
#define NCMDS (sizeof cmds / sizeof cmds[0])

static int cmd_help(struct ax_shell *sh, int argc, char **argv)
{
	size_t i;
	(void)argc; (void)argv;
	for (i = 0; i < NCMDS; i++) {
		ax_shell_puts(sh, "  ");
		ax_shell_puts(sh, cmds[i].name);
		ax_shell_puts(sh, " - ");
		ax_shell_puts(sh, cmds[i].help);
		ax_shell_puts(sh, "\r\n");
	}
	return 0;
}

void ax_shell_init(struct ax_shell *sh, const struct ax_shell_env *env)
{
	sh->env = env;
	sh->last_status = 0;
}

void ax_shell_prompt(struct ax_shell *sh)
{
	ax_shell_puts(sh, AX_SHELL_PROMPT);
}

int ax_shell_exec(struct ax_shell *sh, char *line)
{
	char *argv[AX_SHELL_MAX_ARGS];
	int argc;
	size_t i;

	argc = ax_shell_parse(line, argv, AX_SHELL_MAX_ARGS);
	if (argc < 0) {
		ax_shell_puts(sh, "parse error: unterminated quote or too many arguments\r\n");
		return sh->last_status = 2;
	}
	if (argc == 0)
		return 0;
	for (i = 0; i < NCMDS; i++)
		if (seq(argv[0], cmds[i].name))
			return sh->last_status = cmds[i].fn(sh, argc, argv);
	ax_shell_puts(sh, argv[0]);
	ax_shell_puts(sh, ": command not found\r\n");
	return sh->last_status = 127;
}

int ax_shell_run(struct ax_shell *sh, const struct ax_shell_lineio *in)
{
	char line[AX_SHELL_LINE_MAX];
	int r;

	for (;;) {
		ax_shell_prompt(sh);
		r = in->getline(in->ctx, line, sizeof line);
		if (r < 0)
			break;
		if (r == 0) {
			/* interrupted: the line source already echoed "^C\r\n" */
			continue;
		}
		ax_shell_exec(sh, line);
	}
	return sh->last_status;
}
