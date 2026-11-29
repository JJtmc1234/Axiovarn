/* SPDX-License-Identifier: MIT */
/* MOCK test for kernel/power/power_button_start.c: fake ax_fadt_load, ax_power_button_init, printk and
 * ax_power_off. Passing proves the start-up sequence and its console lines only, not QEMU or real firmware. */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>
#include <ax/power_button.h>
#include "../../../kernel/power/power_button_fadt.h"

static void ax_crash_exit(int sig) { (void)sig; _exit(99); }   /* a crash exits, it never dumps */
__attribute__((constructor)) static void ax_nodump(void)
{
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL };
	for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
		signal(sigs[i], ax_crash_exit);
}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* --- fakes --- */
static char lines[16][160];
static int nlines;
void printk(const char *f, ...)
{
	va_list ap; va_start(ap, f);
	if (nlines < 16) vsnprintf(lines[nlines], sizeof lines[0], f, ap);
	nlines++;
	va_end(ap);
}

static int fadt_rc;
static struct ax_fadt_info fadt_val;
static int fadt_calls;
int ax_fadt_load(struct ax_fadt_info *o)
{
	fadt_calls++;
	if (fadt_rc == AX_FADT_OK) *o = fadt_val;
	return fadt_rc;
}

static void (*handler)(void);
static int sethandler_calls, handler_null_calls;
void ax_power_button_set_handler(void (*fn)(void)) { sethandler_calls++; if (!fn) handler_null_calls++; handler = fn; }

static int init_rc, init_calls, handler_set_at_init;
static struct ax_pwrbtn_cfg init_cfg;
int ax_power_button_init(const struct ax_pwrbtn_cfg *c)
{
	init_calls++;
	handler_set_at_init = handler != NULL;
	init_cfg = *c;
	return init_rc;
}

static int off_calls;
void ax_power_off(void) { off_calls++; }

int ax_power_button_start(void);

static void reset(void)
{
	memset(lines, 0, sizeof lines); nlines = 0;
	fadt_rc = AX_FADT_OK; memset(&fadt_val, 0, sizeof fadt_val);
	fadt_val.pm1a_evt_blk = 0x600; fadt_val.pm1_evt_len = 4; fadt_val.sci_int = 9; fadt_val.flags = 0x84a5;
	fadt_calls = 0; handler = NULL; sethandler_calls = handler_null_calls = 0;
	init_rc = 0; init_calls = 0; handler_set_at_init = 0; memset(&init_cfg, 0, sizeof init_cfg);
	off_calls = 0;
}
static int count_lines(const char *s)
{
	int n = 0;
	for (int i = 0; i < nlines && i < 16; i++) if (strcmp(lines[i], s) == 0) n++;
	return n;
}

int main(void)
{
	/* ok */
	reset();
	CHECK(ax_power_button_start() == 0);
	CHECK(nlines == 1);
	CHECK(count_lines("power: ready for button\n") == 1);
	CHECK(fadt_calls == 1 && init_calls == 1);
	CHECK(handler_set_at_init);                    /* handler registered before init can unmask the SCI */
	CHECK(init_cfg.pm1a_evt == 0x600 && init_cfg.pm1_evt_len == 4 && init_cfg.sci_int == 9);
	CHECK(init_cfg.ctl_method == 0 && init_cfg.hw_reduced == 0);
	CHECK(handler != NULL);
	/* the callback: one line, no shutdown */
	int before = nlines;
	handler();
	CHECK(nlines == before + 1);
	CHECK(count_lines("power: button event\n") == 1);
	CHECK(off_calls == 0);

	/* log rate limit: 2 presses -> 2 lines; 3 -> 3; 4 -> 3 + one notice; 1000 -> still 4 lines */
	static const struct { int presses, ev, notice; } rl[] = { {1,1,0}, {2,2,0}, {3,3,0}, {4,3,1}, {1000,3,1} };
	for (unsigned k = 0; k < sizeof rl / sizeof rl[0]; k++) {
		reset(); CHECK(ax_power_button_start() == 0);
		int base = nlines;
		for (int i = 0; i < rl[k].presses; i++) handler();
		CHECK(nlines - base == rl[k].ev + rl[k].notice);
		CHECK(count_lines("power: button event\n") == rl[k].ev);
		CHECK(count_lines("power: button event (further presses not logged)\n") == rl[k].notice);
		CHECK(off_calls == 0);
	}

	/* FADT flags reach the config */
	reset(); fadt_val.flags |= AX_FADT_PWR_BUTTON; fadt_val.hw_reduced = 1;
	CHECK(ax_power_button_start() == 0);
	CHECK(init_cfg.ctl_method == 1 && init_cfg.hw_reduced == 1);

	/* FADT load failure: one line, init never called, error returned, no ready line */
	reset(); fadt_rc = AX_FADT_E_NOFADT;
	CHECK(ax_power_button_start() == AX_FADT_E_NOFADT);
	CHECK(nlines == 1);
	CHECK(count_lines("power: ready for button\n") == 0);
	CHECK(strstr(lines[0], "FADT load failed (-7)") != NULL);
	CHECK(init_calls == 0 && sethandler_calls == 0);

	/* init failure: one line, handler cleared, error returned */
	reset(); init_rc = AX_PB_E_ACPI_MODE;
	CHECK(ax_power_button_start() == AX_PB_E_ACPI_MODE);
	CHECK(nlines == 1);
	CHECK(count_lines("power: ready for button\n") == 0);
	CHECK(strstr(lines[0], "init failed (-3)") != NULL);
	CHECK(handler == NULL && handler_null_calls == 1);
	reset(); init_rc = AX_PB_E_UNSUPPORTED;
	CHECK(ax_power_button_start() == AX_PB_E_UNSUPPORTED);
	CHECK(nlines == 1 && count_lines("power: ready for button\n") == 0);

	/* POLL mode: nobody polls, so no ready line; positive status passed through; handler stays */
	reset(); init_rc = 1;
	CHECK(ax_power_button_start() == 1);
	CHECK(nlines == 1);
	CHECK(count_lines("power: ready for button\n") == 0);
	CHECK(strstr(lines[0], "POLL mode") != NULL);
	CHECK(handler != NULL);

	/* every outcome leaves shutdown untouched */
	CHECK(off_calls == 0);

	printf("MOCK power_button_start: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
