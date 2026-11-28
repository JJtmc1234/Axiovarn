// SPDX-License-Identifier: MIT
// AXT-SRC: ../vtparse.c
/* Host test suite for ax/vtparse.h. Host tested only: not run in a booted kernel. */
#include "axtest.h"
#include <ax/vtparse.h>
#include <stdarg.h>

static char log_[1024];
static void L(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void L(const char *fmt, ...) { size_t n = strlen(log_); va_list ap; va_start(ap, fmt); vsnprintf(log_ + n, sizeof log_ - n, fmt, ap); va_end(ap); }
static void o_print(void *c, uint8_t ch) { (void)c; L("P(%c)", ch >= 0x20 && ch < 0x7f ? ch : '?'); if (ch >= 0x80) L("[%02x]", ch); }
static void o_exec(void *c, uint8_t ch) { (void)c; L("X(%02x)", ch); }
static void o_move(void *c, enum ax_vt_move m, int n) { (void)c; L("M(%d,%d)", (int)m, n); }
static void o_pos(void *c, int r, int col) { (void)c; L("H(%d,%d)", r, col); }
static void o_ed(void *c, int m) { (void)c; L("ED(%d)", m); }
static void o_el(void *c, int m) { (void)c; L("EL(%d)", m); }
static void o_save(void *c) { (void)c; L("SAVE"); }
static void o_rest(void *c) { (void)c; L("REST"); }
static void o_reset(void *c) { (void)c; L("RESET"); }
static void o_mode(void *c, int p, int n, int on) { (void)c; L("MODE(%d,%d,%d)", p, n, on); }
static void col(const struct ax_vt_color *k)
{
    if (k->kind == AX_VT_COLOR_DEFAULT) L("d");
    else if (k->kind == AX_VT_COLOR_INDEXED) L("i%d", k->index);
    else L("rgb%d.%d.%d", k->r, k->g, k->b);
}
static void o_sgr(void *c, const struct ax_vt_attr *a)
{
    (void)c; L("SGR(f=");
    col(&a->fg); L(",b="); col(&a->bg); L(",%02x)", a->flags);
}

static const struct ax_vt_ops ops = {
    o_print, o_exec, o_move, o_pos, o_ed, o_el, o_sgr, o_save, o_rest, o_mode, o_reset
};


static struct ax_vt vt;
struct tc { const char *name; const char *in; size_t len; const char *want; };
#define T(name, in, want) { name, in, sizeof(in) - 1, want },

static void run_table(const struct tc *t, size_t n)
{
	int bad = 0;
	for (size_t i = 0; i < n; i++) {
		log_[0] = 0;
		ax_vt_init(&vt, &ops, NULL);
		ax_vt_feed_buf(&vt, t[i].in, t[i].len);
		if (strcmp(log_, t[i].want)) {
			fprintf(stderr, "  sub-case %s: got  %s\n  sub-case %s: want %s\n", t[i].name, log_, t[i].name, t[i].want);
			bad++;
		}
	}
	AXT_ASSERT_EQ(bad, 0);
}

static const struct tc tbl_c0_print[] = {
	T("print", "Hi", "P(H)P(i)")
	T("c0", "a\r\n\b\t\a", "P(a)X(0d)X(0a)X(08)X(09)X(07)")
	T("high_bytes_passthrough", "\xc3\xa9", "P(?)[c3]P(?)[a9]")
	T("del_ignored", "a\x7f" "b", "P(a)P(b)")
	T("c0_inside_csi_executes", "\x1b[1\n2A", "X(0a)M(0,12)")
};
AXT_TEST(c0_print) { run_table(tbl_c0_print, sizeof tbl_c0_print / sizeof tbl_c0_print[0]); }

static const struct tc tbl_cursor[] = {
	T("cuu_default", "\x1b[A", "M(0,1)")
	T("cuu_zero", "\x1b[0A", "M(0,1)")
	T("cud_n", "\x1b[5B", "M(1,5)")
	T("cuf", "\x1b[C", "M(2,1)")
	T("cub", "\x1b[12D", "M(3,12)")
	T("cnl_cpl", "\x1b[2E\x1b[3F", "M(4,2)M(5,3)")
	T("cha", "\x1b[7G", "M(6,6)")
	T("vpa", "\x1b[3d", "M(7,2)")
	T("cup_default", "\x1b[H", "H(0,0)")
	T("cup", "\x1b[10;20H", "H(9,19)")
	T("cup_row_only", "\x1b[4H", "H(3,0)")
	T("cup_col_only", "\x1b[;5H", "H(0,4)")
	T("hvp", "\x1b[2;3f", "H(1,2)")
	T("big_param_clamped", "\x1b[99999999A", "M(0,65535)")
};
AXT_TEST(cursor) { run_table(tbl_cursor, sizeof tbl_cursor / sizeof tbl_cursor[0]); }

static const struct tc tbl_erase[] = {
	T("ed", "\x1b[J\x1b[1J\x1b[2J\x1b[3J", "ED(0)ED(1)ED(2)ED(3)")
	T("ed_bad_mode", "\x1b[9J", "")
	T("el", "\x1b[K\x1b[1K\x1b[2K", "EL(0)EL(1)EL(2)")
	T("el_bad_mode", "\x1b[3K", "")
};
AXT_TEST(erase) { run_table(tbl_erase, sizeof tbl_erase / sizeof tbl_erase[0]); }

static const struct tc tbl_save_restore[] = {
	T("save_restore_esc", "\x1b" "7\x1b" "8", "SAVESGR(f=d,b=d,00)REST")
	T("save_restore_csi", "\x1b[s\x1b[u", "SAVE" "REST")
	T("decrc_restores_attr", "\x1b[31m\x1b" "7\x1b[0m\x1b" "8", "SGR(f=i1,b=d,00)SAVESGR(f=d,b=d,00)SGR(f=i1,b=d,00)REST")
};
AXT_TEST(save_restore) { run_table(tbl_save_restore, sizeof tbl_save_restore / sizeof tbl_save_restore[0]); }

static const struct tc tbl_sgr[] = {
	T("sgr_empty_resets", "\x1b[1m\x1b[m", "SGR(f=d,b=d,01)SGR(f=d,b=d,00)")
	T("sgr_semicolon_empty_resets", "\x1b[1m\x1b[;m", "SGR(f=d,b=d,01)SGR(f=d,b=d,00)")
	T("sgr_flags", "\x1b[1;3;4;5;7;8;9m", "SGR(f=d,b=d,fd)")
	T("sgr_flags_off", "\x1b[1;3;4;5;7;8;9;22;23;24;25;27;28;29m", "SGR(f=d,b=d,00)")
	T("sgr_dim", "\x1b[2m", "SGR(f=d,b=d,02)")
	T("sgr_fg16", "\x1b[31m", "SGR(f=i1,b=d,00)")
	T("sgr_bg16", "\x1b[44m", "SGR(f=d,b=i4,00)")
	T("sgr_bright", "\x1b[91;102m", "SGR(f=i9,b=i10,00)")
	T("sgr_default_colors", "\x1b[31;42;39;49m", "SGR(f=d,b=d,00)")
	T("sgr_256_fg", "\x1b[38;5;208m", "SGR(f=i208,b=d,00)")
	T("sgr_256_bg", "\x1b[48;5;17m", "SGR(f=d,b=i17,00)")
	T("sgr_rgb", "\x1b[38;2;1;2;3;48;2;255;0;128m", "SGR(f=rgb1.2.3,b=rgb255.0.128,00)")
	T("sgr_combined", "\x1b[1;31;5;200;4m", "SGR(f=i1,b=d,19)")
	T("sgr_reset_midlist", "\x1b[31;0;42m", "SGR(f=d,b=i2,00)")
	T("sgr_unknown_skipped", "\x1b[99;1m", "SGR(f=d,b=d,01)")
	T("sgr_persist", "\x1b[1m\x1b[31m", "SGR(f=d,b=d,01)SGR(f=i1,b=d,01)")
};
AXT_TEST(sgr) { run_table(tbl_sgr, sizeof tbl_sgr / sizeof tbl_sgr[0]); }

static const struct tc tbl_sgr_malformed[] = {
	T("sgr_256_missing_index", "\x1b[38;5m", "SGR(f=d,b=d,00)")
	T("sgr_256_out_of_range", "\x1b[38;5;300m", "SGR(f=d,b=d,00)")
	T("sgr_rgb_truncated", "\x1b[38;2;1;2m", "SGR(f=d,b=d,00)")
	T("sgr_rgb_out_of_range", "\x1b[38;2;1;2;256m", "SGR(f=d,b=d,00)")
	T("sgr_38_alone", "\x1b[38m", "SGR(f=d,b=d,00)")
	T("sgr_38_bad_mode", "\x1b[38;9;1;31m", "SGR(f=d,b=d,00)")
};
AXT_TEST(sgr_malformed) { run_table(tbl_sgr_malformed, sizeof tbl_sgr_malformed / sizeof tbl_sgr_malformed[0]); }

static const struct tc tbl_malformed[] = {
	T("truncated_csi_pending", "\x1b[12", "")
	T("truncated_esc_pending", "\x1b", "")
	T("esc_restarts_csi", "\x1b[12\x1b[3A", "M(0,3)")
	T("esc_restarts_after_bare_esc", "\x1b\x1b[A", "M(0,1)")
	T("can_cancels", "\x1b[12\x18" "x", "P(x)")
	T("sub_cancels", "\x1b[12\x1a" "x", "P(x)")
	T("too_many_params", "\x1b[1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;16;17m", "")
	T("max_params_ok", "\x1b[1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1m", "SGR(f=d,b=d,01)")
	T("csi_intermediate_ignored", "\x1b[1 qx", "P(x)")
	T("csi_intermediate_then_param", "\x1b[1 2Ax", "P(x)")
	T("colon_ignored", "\x1b[38:5:1mx", "P(x)")
	T("marker_mid_params", "\x1b[1?2Ax", "P(x)")
	T("unknown_final", "\x1b[5zx", "P(x)")
	T("high_byte_aborts_csi", "\x1b[1\xc3x", "P(x)")
	T("unknown_esc", "\x1b" "Zx", "P(x)")
	T("esc_intermediate", "\x1b(Bx", "P(x)")
	T("esc_high_byte", "\x1b\xc3x", "P(x)")
	T("lone_stray_st", "\x1b\\x", "P(x)")
};
AXT_TEST(malformed) { run_table(tbl_malformed, sizeof tbl_malformed / sizeof tbl_malformed[0]); }

static const struct tc tbl_private_modes[] = {
	T("dec_private", "\x1b[?25l\x1b[?25h", "MODE(1,25,0)MODE(1,25,1)")
	T("dec_private_multi", "\x1b[?1;25h", "MODE(1,1,1)MODE(1,25,1)")
	T("dec_private_unknown_final", "\x1b[?25mx", "P(x)")
	T("ansi_mode", "\x1b[4h", "MODE(0,4,1)")
	T("other_marker_ignored", "\x1b[>cx", "P(x)")
};
AXT_TEST(private_modes) { run_table(tbl_private_modes, sizeof tbl_private_modes / sizeof tbl_private_modes[0]); }

static const struct tc tbl_strings[] = {
	T("osc_bel", "\x1b]0;title\x07x", "P(x)")
	T("osc_st", "\x1b]0;title\x1b\\x", "P(x)")
	T("osc_swallows_text", "\x1b]abc def\x1b\\" "ok", "P(o)P(k)")
	T("osc_truncated_pending", "\x1b]0;tit", "")
	T("dcs_st", "\x1bPq#0;2;0;0;0\x1b\\x", "P(x)")
	T("dcs_bel_not_terminator", "\x1bPab\x07" "cd\x1b\\x", "P(x)")
	T("osc_esc_new_seq", "\x1b]0;t\x1b[Ax", "M(0,1)P(x)")
	T("osc_can_cancels", "\x1b]0;t\x18x", "P(x)")
};
AXT_TEST(strings) { run_table(tbl_strings, sizeof tbl_strings / sizeof tbl_strings[0]); }

static const struct tc tbl_misc[] = {
	T("ris", "\x1b[1m\x1b" "c", "SGR(f=d,b=d,01)RESET")
	T("mixed", "a\x1b[31mb\x1b[0mc", "P(a)SGR(f=i1,b=d,00)P(b)SGR(f=d,b=d,00)P(c)")
};
AXT_TEST(misc) { run_table(tbl_misc, sizeof tbl_misc / sizeof tbl_misc[0]); }

AXT_TEST(null_ops_safe)
{
	struct ax_vt_ops none;
	memset(&none, 0, sizeof none);
	ax_vt_init(&vt, &none, NULL);
	ax_vt_feed_buf(&vt, "a\n\x1b[1;2H\x1b[J\x1b[K\x1b[31m\x1b[s\x1b[u\x1b" "7\x1b" "8\x1b" "c\x1b[?25h", 42);
	AXT_ASSERT_EQ(vt.state, AX_VT_GROUND);
}

AXT_TEST(chunking_independent)
{
	const char *s = "x\x1b[1;31;48;5;9mY\x1b[2J\x1b]0;t\x07\x1b[10;3Hz\x1b[9";
	char a[1024];
	log_[0] = 0; ax_vt_init(&vt, &ops, NULL); ax_vt_feed_buf(&vt, s, strlen(s)); strcpy(a, log_);
	log_[0] = 0; ax_vt_init(&vt, &ops, NULL);
	for (const char *p = s; *p; p++) ax_vt_feed(&vt, (uint8_t)*p);
	AXT_ASSERT_STR_EQ(a, log_);
}

AXT_TEST(all_bytes_all_states)
{
	static const char *pfx[] = { "", "\x1b", "\x1b[", "\x1b[1", "\x1b[1 ", "\x1b[?", "\x1b]", "\x1b]\x1b" };
	for (int pre = 0; pre < 8; pre++)
		for (int b = 0; b < 256; b++) {
			ax_vt_init(&vt, &ops, NULL);
			log_[0] = 0;
			ax_vt_feed_buf(&vt, pfx[pre], strlen(pfx[pre]));
			ax_vt_feed(&vt, (uint8_t)b);
			AXT_ASSERT(vt.state <= AX_VT_STRING_ESC);
			AXT_ASSERT(vt.nparams <= AX_VT_MAX_PARAMS);
		}
}

AXT_TEST(abort_and_ignored_counter)
{
	ax_vt_init(&vt, &ops, NULL);
	ax_vt_feed_buf(&vt, "\x1b[12", 4);
	AXT_ASSERT(vt.state != AX_VT_GROUND);
	ax_vt_abort(&vt);
	AXT_ASSERT_EQ(vt.state, AX_VT_GROUND);
	log_[0] = 0;
	ax_vt_feed(&vt, 'x');
	AXT_ASSERT_STR_EQ(log_, "P(x)");
	ax_vt_init(&vt, &ops, NULL);
	ax_vt_feed_buf(&vt, "\x1b[5z", 4);
	AXT_ASSERT_EQ(vt.ignored, 1);
}

AXT_SUITE(vtparse, c0_print, cursor, erase, save_restore, sgr, sgr_malformed, malformed, private_modes, strings, misc, null_ops_safe, chunking_independent, all_bytes_all_states, abort_and_ignored_counter)
