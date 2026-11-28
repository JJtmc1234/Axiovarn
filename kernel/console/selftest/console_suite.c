/* SPDX-License-Identifier: GPL-3.0-only */
/* In-kernel AXV-TEST "console" suite (L03-W11, T007).
 * Freestanding: ax/console.h and ax/shell.h only, no libc, no heap.
 * Markers follow docs/DECISIONS.md and go out through ax_console_write(), so a
 * booted kernel emits them on serial. Status: written against W01's and W12's
 * branches; "host tested only" until a kernel boots it (see STATE.md). */
#include <ax/console.h>
#include <ax/shell.h>
#include <ax/ldisc.h>
#include <ax/console_selftest.h>

#define CAP_MAX 512

static char   cap[2][CAP_MAX];
static size_t capn[2];

static void cap_write(struct ax_console_sink *s, const char *b, size_t n)
{
	size_t i = (size_t)(uintptr_t)s->priv;
	for (size_t k = 0; k < n && capn[i] < CAP_MAX; k++)
		cap[i][capn[i]++] = b[k];
}

/* Scripted RX source for the polling path. */
static const char *rx_script;
static size_t      rx_pos;
static int rx_read(struct ax_console_sink *s)
{
	(void)s;
	return (rx_script && rx_script[rx_pos]) ? (unsigned char)rx_script[rx_pos++] : -1;
}

static struct ax_console_sink sink_a = { .name = "capA", .write = cap_write, .priv = (void *)0 };
static struct ax_console_sink sink_b = { .name = "capB", .write = cap_write, .priv = (void *)1 };
static struct ax_console_sink sink_rx = { .name = "capRx", .flags = AX_CSINK_SERIAL, .write = cap_write, .read_byte = rx_read, .priv = (void *)0 };

static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int eq(int i, const char *want)
{
	size_t n = slen(want);
	if (capn[i] != n) return 0;
	for (size_t k = 0; k < n; k++) if (cap[i][k] != want[k]) return 0;
	return 1;
}
static void cap_reset(void) { capn[0] = capn[1] = 0; }

static int npass, nfail, nskip;

static void out(const char *s) { ax_console_write(s, slen(s)); }
static void out_num(int v)
{
	char r[12]; int t = 0;
	do { r[t++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (t) ax_console_write(&r[--t], 1);
}
static void result(const char *verdict, const char *name, const char *why)
{
	out("AXV-TEST "); out(verdict); out(" console."); out(name);
	if (why) { out(" "); out(why); }
	out("\n");
}
static void check(const char *name, int ok, const char *why)
{
	if (ok) { npass++; result("PASS", name, 0); }
	else    { nfail++; result("FAIL", name, why); }
}
__attribute__((unused)) static void skip(const char *name, const char *why)
{
	nskip++; result("SKIP", name, why);
}

/* Shell glue: shell output goes into capture buffer 0. */
static void sh_write(void *ctx, const char *s, size_t n) { (void)ctx; cap_write(&sink_a, s, n); }

static int shell_run(const char *line, const char *want_out, int want_status, const char *name)
{
	char buf[64];
	struct ax_shell sh;
	struct ax_shell_env env = { .write = sh_write };
	size_t n = slen(line);
	if (n >= sizeof buf) return 0;
	for (size_t i = 0; i <= n; i++) buf[i] = line[i];
	ax_shell_init(&sh, &env);
	cap_reset();
	int st = ax_shell_exec(&sh, buf);
	check(name, st == want_status && eq(0, want_out), "shell output or status differs");
	return st;
}

static void ld_echo(void *ctx, const char *s, size_t n) { (void)ctx; cap_write(&sink_b, s, n); }
static int streq(const char *a, const char *b) { size_t n = slen(a); return n == slen(b) && !__builtin_memcmp(a, b, n); }
static enum ax_ldisc_event feed(struct ax_ldisc *ld, const char *bytes)
{
	enum ax_ldisc_event ev = AX_LDISC_NONE;
	for (; *bytes; bytes++) ev = ax_ldisc_input(ld, (uint8_t)*bytes);
	return ev;
}

int ax_console_suite_run(void)
{
	npass = nfail = nskip = 0;
	ax_conin_init(); /* start from empty input rings */
	out("AXV-TEST BEGIN console\n");

	/* output: fan-out reaches every sink, raw bytes. Capture sinks are removed
	 * before results are printed so markers never pollute the buffers. */
	cap_reset();
	int ra = ax_console_register(&sink_a), rb = ax_console_register(&sink_b);
	ax_console_write("ab", 2);
	ax_console_puts("c\n");
	ax_console_unregister(&sink_a); ax_console_unregister(&sink_b);
	check("sinks_register", ra == AX_CON_OK && rb == AX_CON_OK, "register failed");
	check("output_fanout", eq(0, "abc\n") && eq(1, "abc\n"), "sinks did not both receive abc\\n");

	/* input injected through the push API, read back non-blocking. */
	{
		uint8_t in[3] = { 'h', 'i', '\r' }, got[8];
		long n = ax_console_read(got, sizeof got, AX_CREAD_NONBLOCK);
		int drained = (n == AX_CON_EAGAIN);
		ax_console_input_push(AX_CONIN_SERIAL, in, 3);
		size_t avail = ax_console_input_avail();
		n = ax_console_read(got, sizeof got, AX_CREAD_NONBLOCK);
		check("input_empty_eagain", drained, "empty read did not return EAGAIN");
		check("input_push_read", avail == 3 && n == 3 && got[0] == 'h' && got[1] == 'i' && got[2] == '\r',
		      "pushed bytes not read back in order");
	}

	/* polling path: sink read_byte -> ax_console_poll -> ring -> read. */
	{
		uint8_t got[8];
		rx_script = "ok"; rx_pos = 0;
		int rr = ax_console_register(&sink_rx);
		size_t pushed = ax_console_poll();
		ax_console_unregister(&sink_rx);
		long n = ax_console_read(got, sizeof got, AX_CREAD_NONBLOCK);
		check("input_poll", rr == AX_CON_OK && pushed == 2 && n == 2 && got[0] == 'o' && got[1] == 'k',
		      "poll did not deliver scripted RX bytes");
	}

	/* debug shell (W12) driven with injected command lines. */
	shell_run("echo hello", "hello\r\n", 0, "shell_echo");
	shell_run("echo -n hi", "hi", 0, "shell_echo_n");
	shell_run("version", AX_VERSION_STRING "\r\n", 0, "shell_version");
	shell_run("nosuchcmd", "nosuchcmd: command not found\r\n", 127, "shell_unknown");
	shell_run("   ", "", 0, "shell_empty");

	/* line discipline (W07): injected bytes, echo recorded in capture buffer 1. */
	{
		static struct ax_ldisc ld;
		const char *l; size_t n; enum ax_ldisc_event ev;

		cap_reset(); ax_ldisc_init(&ld, ld_echo, 0);
		ev = feed(&ld, "echx\x7fo\r");
		l = ax_ldisc_line(&ld, &n);
		check("line_backspace", ev == AX_LDISC_LINE && n == 4 && streq(l, "echo") && eq(1, "echx\b \bo\r\n"),
		      "backspace did not edit line or echo differs");

		cap_reset(); ax_ldisc_init(&ld, ld_echo, 0);
		ev = feed(&ld, "echo junk\x15" "echo clean\r");
		l = ax_ldisc_line(&ld, &n);
		check("line_kill_ctrl_u", ev == AX_LDISC_LINE && streq(l, "echo clean"), "Ctrl-U did not kill the line");

		cap_reset(); ax_ldisc_init(&ld, ld_echo, 0);
		ev = feed(&ld, "echo never\x03");
		int intr = (ev == AX_LDISC_INTR);
		ev = feed(&ld, "x\r");
		l = ax_ldisc_line(&ld, &n);
		check("line_abort_ctrl_c", intr && ev == AX_LDISC_LINE && streq(l, "x"), "Ctrl-C did not discard the line");

		ax_ldisc_init(&ld, ld_echo, 0);
		check("line_eof_ctrl_d", feed(&ld, "\x04") == AX_LDISC_EOF, "Ctrl-D on empty line is not EOF");

		/* end to end: edited line goes to the shell, output is the edited result */
		ax_ldisc_init(&ld, ld_echo, 0);
		ev = feed(&ld, "ech\x7fho hi\r");
		l = ax_ldisc_line(&ld, &n);
		char cmd[64];
		int fit = ev == AX_LDISC_LINE && n < sizeof cmd;
		if (fit) for (size_t i = 0; i <= n; i++) cmd[i] = l[i];
		if (fit) shell_run(cmd, "hi\r\n", 0, "line_to_shell");
		else check("line_to_shell", 0, "no line from ldisc");
	}

	out("AXV-TEST END console pass="); out_num(npass);
	out(" fail="); out_num(nfail);
	out(" skip="); out_num(nskip);
	out("\n");
	return nfail;
}
