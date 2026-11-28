// SPDX-License-Identifier: MIT
// AXT-SRC: ../shell.c ../shell_ldisc.c ../ldisc/ldisc.c
/* Host test for the debug shell. Host tested only: not run in a booted kernel. */
#include "axtest.h"
#include <ax/shell.h>
#include <ax/ldisc.h>

static char out[1024];
static size_t olen;
static int cleared;
static unsigned long long fake_ms = 12345;
static int have_timer;

static void w(void *c, const char *s, size_t n)
{
	(void)c;
	if (olen + n >= sizeof out) return;
	memcpy(out + olen, s, n); olen += n; out[olen] = 0;
}
static void clr(void *c) { (void)c; cleared++; }
static int up(void *c, unsigned long long *ms)
{
	(void)c;
	if (!have_timer) return -1;
	*ms = fake_ms; return 0;
}
static struct ax_shell_env env = { w, clr, up, 0 };

static int run(const char *line)
{
	struct ax_shell sh; char buf[256];
	olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	strncpy(buf, line, sizeof buf - 1); buf[sizeof buf - 1] = 0;
	return ax_shell_exec(&sh, buf);
}

AXT_TEST(parse_ws)
{
	char b[64] = "  a  b\tc ", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), 3);
	AXT_ASSERT_STR_EQ(av[0], "a"); AXT_ASSERT_STR_EQ(av[1], "b"); AXT_ASSERT_STR_EQ(av[2], "c");
}
AXT_TEST(parse_quotes)
{
	char b[64] = "echo \"a b\" 'c  d' e\\ f", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), 4);
	AXT_ASSERT_STR_EQ(av[1], "a b"); AXT_ASSERT_STR_EQ(av[2], "c  d"); AXT_ASSERT_STR_EQ(av[3], "e f");
}
AXT_TEST(parse_empty_arg)
{
	char b[64] = "x ''", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), 2);
	AXT_ASSERT_STR_EQ(av[1], "");
}
AXT_TEST(parse_unterminated)
{
	char b[64] = "echo \"oops", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), -1);
}
AXT_TEST(parse_too_many)
{
	char b[64] = "a b c d", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 3), -1);
}
AXT_TEST(parse_blank)
{
	char b[64] = "   ", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), 0);
}
AXT_TEST(parse_trailing_backslash)
{
	char b[64] = "echo a\\", *av[16];
	AXT_ASSERT_EQ(ax_shell_parse(b, av, 16), -1);
}
AXT_TEST(exec_empty_quote_arg)
{
	AXT_ASSERT_EQ(run("echo '' x"), 0);
	AXT_ASSERT_STR_EQ(out, " x\r\n");
}
AXT_TEST(null_write_tolerated)
{
	struct ax_shell nsh; struct ax_shell_env nenv = { 0, 0, 0, 0 }; char l[] = "version";
	ax_shell_init(&nsh, &nenv);
	AXT_ASSERT_EQ(ax_shell_exec(&nsh, l), 0);
}
AXT_TEST(empty_line) { AXT_ASSERT_EQ(run(""), 0); AXT_ASSERT_EQ(olen, 0); }
AXT_TEST(echo) { AXT_ASSERT_EQ(run("echo hi  there"), 0); AXT_ASSERT_STR_EQ(out, "hi there\r\n"); }
AXT_TEST(echo_n) { AXT_ASSERT_EQ(run("echo -n x"), 0); AXT_ASSERT_STR_EQ(out, "x"); }
AXT_TEST(version) { AXT_ASSERT_EQ(run("version"), 0); AXT_ASSERT_STR_EQ(out, AX_VERSION_STRING "\r\n"); }
AXT_TEST(help)
{
	AXT_ASSERT_EQ(run("help"), 0);
	AXT_ASSERT(strstr(out, "echo") && strstr(out, "uptime"));
}
AXT_TEST(clear_hook) { cleared = 0; AXT_ASSERT_EQ(run("clear"), 0); AXT_ASSERT_EQ(cleared, 1); }
AXT_TEST(unknown)
{
	AXT_ASSERT_EQ(run("frobnicate"), 127);
	AXT_ASSERT(strstr(out, "command not found"));
}
AXT_TEST(uptime_unavailable)
{
	have_timer = 0;
	AXT_ASSERT_EQ(run("uptime"), 1);
	AXT_ASSERT(strstr(out, "unavailable"));
}
AXT_TEST(uptime_value)
{
	have_timer = 1;
	AXT_ASSERT_EQ(run("uptime"), 0);
	AXT_ASSERT_STR_EQ(out, "12.3 s\r\n");
	have_timer = 0;
}
AXT_TEST(parse_error_status)
{
	AXT_ASSERT_EQ(run("echo 'x"), 2);
	AXT_ASSERT(strstr(out, "parse error"));
}

static const char *script[8];
static int spos;
static int fake_get(void *c, char *buf, size_t cap)
{
	const char *l; (void)c; (void)cap;
	l = script[spos++];
	if (!l) return -1;
	if (!strcmp(l, "^C")) { w(0, "^C\r\n", 4); return 0; } /* source echoes, like the ldisc */
	strcpy(buf, l);
	return 1;
}
AXT_TEST(run_loop)
{
	struct ax_shell sh; struct ax_shell_lineio io = { fake_get, 0 };
	script[0] = "echo a"; script[1] = "^C"; script[2] = "nope"; script[3] = 0; spos = 0;
	olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	AXT_ASSERT_EQ(ax_shell_run(&sh, &io), 127);
	AXT_ASSERT_STR_EQ(out, AX_SHELL_PROMPT "a\r\n" AX_SHELL_PROMPT "^C\r\n" AX_SHELL_PROMPT
		"nope: command not found\r\n" AX_SHELL_PROMPT);
}

static const char *inp;
static size_t ipos;
static int fake_byte(void *c) { (void)c; return inp[ipos] ? (unsigned char)inp[ipos++] : -1; }

AXT_TEST(ldisc_e2e_run)
{
	static struct ax_ldisc ld; struct ax_shell sh; struct ax_shell_ldisc a;
	ax_ldisc_init(&ld, w, 0);
	ax_shell_ldisc_init(&a, &ld, fake_byte, 0);
	inp = "echo hel\blo\r" "\x03" "version\r"; ipos = 0;
	olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	AXT_ASSERT_EQ(ax_shell_run(&sh, &a.io), 0);
	AXT_ASSERT(strstr(out, "helo\r\n") && strstr(out, "^C") && strstr(out, "Axiovarn"));
}
AXT_TEST(ctrl_c_echoed_exactly_once)
{
	static struct ax_ldisc ld; struct ax_shell sh; struct ax_shell_ldisc a;
	const char *p; int n = 0;
	ax_ldisc_init(&ld, w, 0);
	ax_shell_ldisc_init(&a, &ld, fake_byte, 0);
	inp = "echo never\x03"; ipos = 0; olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	ax_shell_run(&sh, &a.io);
	for (p = out; (p = strstr(p, "^C")); p += 2) n++;
	AXT_ASSERT_EQ(n, 1);
	AXT_ASSERT(strstr(out, "^C\r\n" AX_SHELL_PROMPT));
}

AXT_TEST(ldisc_eof_stops)
{
	static struct ax_ldisc ld; struct ax_shell sh; struct ax_shell_ldisc a;
	ax_ldisc_init(&ld, w, 0);
	ax_shell_ldisc_init(&a, &ld, fake_byte, 0);
	inp = "\x04"; ipos = 0; olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	AXT_ASSERT_EQ(ax_shell_run(&sh, &a.io), 0);
}

AXT_TEST(ldisc_max_line_not_truncated)
{
	static struct ax_ldisc ld; static char in[300]; struct ax_shell sh; struct ax_shell_ldisc a;
	size_t i;
	memcpy(in, "echo ", 5);
	for (i = 5; i < AX_LDISC_LINE_MAX; i++) in[i] = 'x';
	in[AX_LDISC_LINE_MAX] = '\r'; in[AX_LDISC_LINE_MAX + 1] = 0;
	ax_ldisc_init(&ld, 0, 0);
	ax_shell_ldisc_init(&a, &ld, fake_byte, 0);
	inp = in; ipos = 0; olen = 0; out[0] = 0;
	ax_shell_init(&sh, &env);
	ax_shell_run(&sh, &a.io);
	AXT_ASSERT_EQ(olen, strlen(AX_SHELL_PROMPT) * 2 + (AX_LDISC_LINE_MAX - 5) + 2);
}

AXT_SUITE(shell, parse_ws, parse_quotes, parse_empty_arg, parse_unterminated, parse_too_many,
	parse_blank, parse_trailing_backslash, exec_empty_quote_arg, null_write_tolerated,
	empty_line, echo, echo_n, version, help, clear_hook, unknown, uptime_unavailable,
	uptime_value, parse_error_status, run_loop, ldisc_e2e_run, ctrl_c_echoed_exactly_once, ldisc_eof_stops, ldisc_max_line_not_truncated)
