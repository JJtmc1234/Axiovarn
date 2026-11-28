// SPDX-License-Identifier: MIT
// AXT-SRC: ../ldisc/ldisc.c
/* Host tests for the console line discipline. Host tested only. */
#include "axtest.h"
#include <ax/ldisc.h>

/* Tiny terminal model: interprets echo bytes (BS, CR, LF, printable) so tests
 * can check that what the user would SEE matches the edit buffer + cursor. */
#define SCR_W 512
static struct {
	char cell[SCR_W][5]; /* one UTF-8 character per cell, NUL terminated */
	size_t col, last;
	char raw[8192];
	size_t rawn;
} scr;

static void scr_blank(void)
{
	for (size_t i = 0; i < SCR_W; i++) {
		scr.cell[i][0] = ' ';
		scr.cell[i][1] = 0;
	}
	scr.col = scr.last = 0;
}

static void scr_clear(void)
{
	scr_blank();
	scr.rawn = 0;
}

static void echo(void *ctx, const char *s, size_t n)
{
	(void)ctx;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (scr.rawn < sizeof scr.raw)
			scr.raw[scr.rawn++] = (char)c;
		if (c == '\b') {
			if (scr.col) scr.col--;
		} else if (c == '\r') {
			scr.col = 0;
		} else if (c == '\n') {
			scr_blank();
		} else if ((c & 0xC0) == 0x80) { /* continuation: joins last cell */
			size_t l = strlen(scr.cell[scr.last]);
			if (l < 4) { scr.cell[scr.last][l] = (char)c; scr.cell[scr.last][l + 1] = 0; }
		} else if (scr.col < SCR_W) {
			scr.last = scr.col++;
			scr.cell[scr.last][0] = (char)c;
			scr.cell[scr.last][1] = 0;
		}
	}
}

static struct ax_ldisc ld;

static void setup(void)
{
	scr_clear();
	ax_ldisc_init(&ld, echo, NULL);
}

static enum ax_ldisc_event feed(const char *s)
{
	enum ax_ldisc_event ev = AX_LDISC_NONE;
	for (; *s; s++) {
		enum ax_ldisc_event e = ax_ldisc_input(&ld, (uint8_t)*s);
		if (e != AX_LDISC_NONE)
			ev = e;
	}
	return ev;
}

/* The screen must show exactly the buffer, cursor in the right column. */
static int consistent(void)
{
	size_t len, cur;
	const char *t = ax_ldisc_text(&ld, &len, &cur);
	size_t col = 0, i = 0;
	size_t curcol = 0;
	while (i < len) {
		size_t j = i + 1;
		while (j < len && ((unsigned char)t[j] & 0xC0) == 0x80) j++;
		if (i < cur) curcol++;
		if (col >= SCR_W || strlen(scr.cell[col]) != j - i ||
		    memcmp(scr.cell[col], t + i, j - i))
			return 0;
		col++;
		i = j;
	}
	if (scr.col != curcol) return 0;
	for (; col < SCR_W; col++)
		if (strcmp(scr.cell[col], " ")) return 0;
	return 1;
}

#define TEXT_IS(s) do { size_t l_; AXT_ASSERT_STR_EQ(ax_ldisc_text(&ld, &l_, NULL), (s)); \
	AXT_ASSERT_EQ(l_, strlen(s)); AXT_ASSERT(consistent()); } while (0)
#define CUR_IS(n) do { size_t c_; ax_ldisc_text(&ld, NULL, &c_); AXT_ASSERT_EQ(c_, (n)); } while (0)

#define UP "\x1b[A"
#define DOWN "\x1b[B"
#define RIGHT "\x1b[C"
#define LEFT "\x1b[D"

AXT_TEST(typing_echo_exact)
{
	setup();
	feed("ab");
	AXT_ASSERT_EQ(scr.rawn, 2);
	AXT_ASSERT_MEM_EQ(scr.raw, "ab", 2);
	TEXT_IS("ab");
}

AXT_TEST(backspace_at_end)
{
	setup();
	feed("abc\x7f");
	TEXT_IS("ab");
	AXT_ASSERT_MEM_EQ(scr.raw + 3, "\b \b", 3); /* classic erase sequence */
	feed("\b");
	TEXT_IS("a");
	feed("\x7f\x7f\x7f"); /* extra on empty line: no-op */
	TEXT_IS("");
	AXT_ASSERT_EQ(scr.col, 0);
}

AXT_TEST(enter_returns_line)
{
	setup();
	AXT_ASSERT_EQ(feed("hello\r"), AX_LDISC_LINE);
	size_t n;
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "hello");
	AXT_ASSERT_EQ(n, 5);
	TEXT_IS("");
	AXT_ASSERT_EQ(feed("x\n"), AX_LDISC_LINE); /* LF also ends a line */
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "x");
	AXT_ASSERT_EQ(feed("\r"), AX_LDISC_LINE); /* empty line is a line */
	AXT_ASSERT_EQ(n = 99, 99);
	ax_ldisc_line(&ld, &n);
	AXT_ASSERT_EQ(n, 0);
}

/* Keyboard (PS/2) sends CR and 0x7f; serial may send LF and 0x08. Both work. */
AXT_TEST(cr_lf_and_bs_del_equivalent)
{
	const char *eol[] = { "\r", "\n" };
	const char *bs[] = { "\x08", "\x7f" };
	for (int i = 0; i < 2; i++)
		for (int j = 0; j < 2; j++) {
			char in[32];
			size_t n;
			setup();
			snprintf(in, sizeof in, "abcd%s%sX%s", bs[j], bs[j], eol[i]);
			AXT_ASSERT_EQ(feed(in), AX_LDISC_LINE);
			AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "abX");
			AXT_ASSERT_EQ(n, 3);
			/* echo of the end of line is CRLF either way */
			AXT_ASSERT_MEM_EQ(scr.raw + scr.rawn - 2, "\r\n", 2);
			setup();
			snprintf(in, sizeof in, "abc" LEFT "%s", bs[j]);
			feed(in);
			TEXT_IS("ac");
		}
}

AXT_TEST(cursor_left_right_insert)
{
	setup();
	feed("ac" LEFT "b");
	TEXT_IS("abc");
	CUR_IS(2);
	feed(RIGHT RIGHT); /* second is a no-op at end */
	CUR_IS(3);
	feed(LEFT LEFT LEFT LEFT); /* extra left is a no-op at start */
	CUR_IS(0);
	feed("X");
	TEXT_IS("Xabc");
	AXT_ASSERT_EQ(feed("\r"), AX_LDISC_LINE);
}

AXT_TEST(backspace_in_middle)
{
	setup();
	feed("abcd" LEFT LEFT "\x7f");
	TEXT_IS("acd");
	CUR_IS(1);
}

AXT_TEST(home_end_delete_keys)
{
	setup();
	feed("abc\x01");
	CUR_IS(0);
	feed("\x05");
	CUR_IS(3);
	feed("\x1b[H");
	CUR_IS(0);
	feed("\x1b[3~"); /* Delete */
	TEXT_IS("bc");
	feed("\x1b[F");
	CUR_IS(2);
	feed("\x1b[1~");
	CUR_IS(0);
	feed("\x1b[4~");
	CUR_IS(2);
	feed("\x1bOD\x1bOH");
	CUR_IS(0);
	feed("\x1b[1;5C"); /* ctrl-right: modifier ignored, acts as right */
	CUR_IS(1);
}

AXT_TEST(ctrl_u_kills_to_start)
{
	setup();
	feed("hello world");
	feed("\x15");
	TEXT_IS("");
	feed("one two" LEFT LEFT LEFT "\x15");
	TEXT_IS("two");
	CUR_IS(0);
	feed("\x15"); /* at start: no-op */
	TEXT_IS("two");
}

AXT_TEST(ctrl_w_kills_word)
{
	setup();
	feed("foo bar  baz");
	feed("\x17");
	TEXT_IS("foo bar  ");
	feed("\x17");
	TEXT_IS("foo ");
	feed("\x17");
	TEXT_IS("");
	feed("\x17"); /* empty: no-op */
	TEXT_IS("");
	feed("ab cd" LEFT LEFT "\x17");
	TEXT_IS("cd");
	CUR_IS(0);
}

AXT_TEST(ctrl_k_kills_to_end)
{
	setup();
	feed("abcdef" LEFT LEFT LEFT "\x0b");
	TEXT_IS("abc");
	CUR_IS(3);
}

AXT_TEST(ctrl_c_interrupts)
{
	setup();
	feed("junk");
	AXT_ASSERT_EQ(feed("\x03"), AX_LDISC_INTR);
	TEXT_IS("");
	AXT_ASSERT(scr.rawn >= 6);
	AXT_ASSERT_MEM_EQ(scr.raw + scr.rawn - 4, "^C\r\n", 4);
	/* history must not get the discarded line */
	feed(UP);
	TEXT_IS("");
}

AXT_TEST(ctrl_d_eof_and_delete)
{
	setup();
	AXT_ASSERT_EQ(feed("\x04"), AX_LDISC_EOF);
	feed("abc" LEFT "\x04"); /* non-empty: delete char under cursor */
	TEXT_IS("ab");
	AXT_ASSERT_EQ(feed("\x04"), AX_LDISC_NONE);
	TEXT_IS("ab");
}

AXT_TEST(history_up_down)
{
	setup();
	feed("one\r");
	feed("two\r");
	feed("three\r");
	feed("par");
	feed(UP);
	TEXT_IS("three");
	feed(UP);
	TEXT_IS("two");
	feed(UP);
	TEXT_IS("one");
	feed(UP); /* oldest: stays */
	TEXT_IS("one");
	feed(DOWN);
	TEXT_IS("two");
	feed(DOWN DOWN);
	TEXT_IS("par"); /* partial line restored */
	CUR_IS(3);
	feed(DOWN);
	TEXT_IS("par");
	feed("\x10");
	TEXT_IS("three"); /* Ctrl-P */
	feed("\x0e");
	TEXT_IS("par"); /* Ctrl-N */
}

AXT_TEST(history_edit_and_run_recalled)
{
	setup();
	feed("echo hi\r");
	feed(UP "\x7f" "o\r");
	size_t n;
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "echo ho");
	feed(UP);
	TEXT_IS("echo ho");
	feed(UP);
	TEXT_IS("echo hi");
}

AXT_TEST(history_shorter_entry_clears_tail)
{
	setup();
	feed("a\r");
	feed("long long line\r");
	feed(UP UP);
	TEXT_IS("a");
	feed(DOWN);
	TEXT_IS("long long line");
}

AXT_TEST(history_dedup_and_skip_empty)
{
	setup();
	feed("ls\r");
	feed("ls\r");
	feed("\r");
	feed(UP);
	TEXT_IS("ls");
	feed(UP);
	TEXT_IS("ls"); /* only one entry */
	feed(DOWN);
	TEXT_IS("");
}

AXT_TEST(history_wraps_after_max)
{
	setup();
	char b[16];
	for (int i = 0; i < AX_LDISC_HIST_MAX + 5; i++) {
		snprintf(b, sizeof b, "cmd%d\r", i);
		feed(b);
	}
	for (int i = 0; i < AX_LDISC_HIST_MAX; i++)
		feed(UP);
	snprintf(b, sizeof b, "cmd%d", 5); /* oldest kept */
	TEXT_IS(b);
	feed(UP);
	TEXT_IS(b);
	feed(DOWN);
	snprintf(b, sizeof b, "cmd%d", 6);
	TEXT_IS(b);
}

AXT_TEST(line_max_enforced)
{
	setup();
	for (int i = 0; i < AX_LDISC_LINE_MAX + 50; i++)
		ax_ldisc_input(&ld, 'x');
	size_t len;
	ax_ldisc_text(&ld, &len, NULL);
	AXT_ASSERT_EQ(len, AX_LDISC_LINE_MAX);
	AXT_ASSERT(consistent());
	AXT_ASSERT_EQ(ax_ldisc_input(&ld, '\r'), AX_LDISC_LINE);
	ax_ldisc_line(&ld, &len);
	AXT_ASSERT_EQ(len, AX_LDISC_LINE_MAX);
	for (int i = 0; i < 3; i++) ax_ldisc_input(&ld, 'y');
	feed(UP);
	TEXT_IS(ax_ldisc_line(&ld, NULL));
}

AXT_TEST(ignored_bytes)
{
	setup();
	feed("a\t\x01\x05\x1b" "b\x80\xff\xc0\x00");
	/* TAB ignored; lone ESC dropped then 'b' typed; stray/invalid bytes ignored */
	TEXT_IS("ab");
	feed("\x1b[99Z\x1b[?25h\x1bOQ"); /* unknown sequences swallowed */
	TEXT_IS("ab");
	feed("\x1b[1\rz"); /* CSI aborted by CR which ends the line */
	size_t n;
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "ab");
	TEXT_IS("z");
	feed("\x1b\x1b[D");
	CUR_IS(0);
}

AXT_TEST(utf8_passthrough_and_editing)
{
	setup();
	feed("a\xc3\xa9" "b\xe2\x82\xac" "c\xf0\x9f\x98\x80"); /* a é b € c 😀 */
	TEXT_IS("a\xc3\xa9" "b\xe2\x82\xac" "c\xf0\x9f\x98\x80");
	AXT_ASSERT_EQ(scr.rawn, 1 + 2 + 1 + 3 + 1 + 4); /* echoed unmodified */
	feed("\x7f"); /* backspace removes the whole emoji */
	TEXT_IS("a\xc3\xa9" "b\xe2\x82\xac" "c");
	feed(LEFT LEFT);
	CUR_IS(4); /* before the euro sign: a(1) é(2) b(1) */
	feed("\x7f");
	TEXT_IS("a\xc3\xa9\xe2\x82\xac" "c");
	feed(RIGHT "\x1b[3~"); /* delete the 'c' after the euro */
	TEXT_IS("a\xc3\xa9\xe2\x82\xac");
	feed("\x01\x1b[3~");
	TEXT_IS("\xc3\xa9\xe2\x82\xac");
	feed("\x1b[3~");
	TEXT_IS("\xe2\x82\xac");
	feed("\x05\x15");
	TEXT_IS("");
	feed("h\xc3\xa9llo w\xc3\xb6rld\x17");
	TEXT_IS("h\xc3\xa9llo ");
	AXT_ASSERT_EQ(feed("\r"), AX_LDISC_LINE);
	size_t n;
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&ld, &n), "h\xc3\xa9llo ");
	feed(UP);
	TEXT_IS("h\xc3\xa9llo ");
}

AXT_TEST(utf8_malformed_dropped)
{
	setup();
	feed("a");
	feed("\xc3");          /* truncated by ASCII: dropped */
	feed("b");
	feed("\xe2\x82");     /* truncated by another lead */
	feed("\xc3\xa9");
	feed("\xc0\x80");     /* overlong */
	feed("\xe0\x80\x80"); /* overlong 3-byte */
	feed("\xed\xa0\x80"); /* surrogate */
	feed("\xf4\x90\x80\x80"); /* > U+10FFFF */
	feed("\xf5\x80\x80\x80"); /* invalid lead */
	feed("\xc3\x1b[D");  /* ESC aborts pending sequence, then acts as left */
	TEXT_IS("ab\xc3\xa9");
	CUR_IS(2); /* ESC [ D moved left over the whole é (byte index 2) */
}

AXT_TEST(utf8_line_limit_in_bytes)
{
	setup();
	for (int i = 0; i < AX_LDISC_LINE_MAX; i++)
		ax_ldisc_input(&ld, 'x');
	feed("\x7f");
	size_t len;
	feed("\xc3\xa9"); /* needs 2 bytes, only 1 free: rejected whole */
	ax_ldisc_text(&ld, &len, NULL);
	AXT_ASSERT_EQ(len, AX_LDISC_LINE_MAX - 1);
	AXT_ASSERT(consistent());
	feed("z");
	ax_ldisc_text(&ld, &len, NULL);
	AXT_ASSERT_EQ(len, AX_LDISC_LINE_MAX);
}

AXT_TEST(null_echo_ok)
{
	struct ax_ldisc q;
	ax_ldisc_init(&q, NULL, NULL);
	for (const char *s = "abc" LEFT "\x7f\r"; *s; s++)
		ax_ldisc_input(&q, (uint8_t)*s);
	size_t n;
	AXT_ASSERT_STR_EQ(ax_ldisc_line(&q, &n), "ac");
}

/* Random byte soup: after every byte the display must match the buffer. */
AXT_TEST(fuzz_display_matches_buffer)
{
	static const char *frag[] = {
		"a", "b", " ", "z", "Q", "\x7f", "\x08", "\x15", "\x17", "\x0b",
		"\x01", "\x05", "\x02", "\x06", "\x04", UP, DOWN, LEFT, RIGHT,
		"\x1b[3~", "\x1b[H", "\x1b[F", "\x1b[1;5D", "\x1bOA", "\x1b", "\x09",
		"\r", "\x03", "\x10", "\x0e", "word ", "  ", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "\xc3", "\x80", "\xff"
	};
	const size_t nf = sizeof frag / sizeof frag[0];
	uint32_t s = 12345;
	setup();
	for (int i = 0; i < 200000; i++) {
		s = s * 1664525u + 1013904223u;
		const char *f = frag[(s >> 16) % nf];
		enum ax_ldisc_event e = AX_LDISC_NONE;
		for (; *f; f++) {
			enum ax_ldisc_event x = ax_ldisc_input(&ld, (uint8_t)*f);
			if (x != AX_LDISC_NONE) e = x;
		}
		if (e == AX_LDISC_LINE || e == AX_LDISC_INTR)
			scr_clear(); /* terminal moved to a fresh line */
		if (scr.rawn > sizeof scr.raw - 600) scr.rawn = 0;
		size_t len, cur;
		ax_ldisc_text(&ld, &len, &cur);
		if (!(cur <= len && len <= AX_LDISC_LINE_MAX && consistent()))
			AXT__FAIL("display mismatch at step %d", i);
	}
}

AXT_SUITE(ldisc, typing_echo_exact, backspace_at_end, enter_returns_line,
	cr_lf_and_bs_del_equivalent,
	cursor_left_right_insert, backspace_in_middle, home_end_delete_keys,
	ctrl_u_kills_to_start, ctrl_w_kills_word, ctrl_k_kills_to_end,
	ctrl_c_interrupts, ctrl_d_eof_and_delete, history_up_down,
	history_edit_and_run_recalled, history_shorter_entry_clears_tail,
	history_dedup_and_skip_empty, history_wraps_after_max, line_max_enforced,
	ignored_bytes, utf8_passthrough_and_editing, utf8_malformed_dropped,
	utf8_line_limit_in_bytes, null_echo_ok, fuzz_display_matches_buffer)
