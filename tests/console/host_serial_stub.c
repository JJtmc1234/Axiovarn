/* SPDX-License-Identifier: MIT */
/* HOST-ONLY fakes for tests/console/run-start-host.sh. Not kernel code.
 * - ax_serial_console_rx_service(): fake UART and a fake tty: feeds scripted serial bytes, claims
 *   and releases console input (ax_console_input_claim) to prove the shell stays off the rings,
 *   then queues fake i8042 scancodes and ends the run.
 * - fake i8042 controller behind ax_console_start_kbd_io (set 1, translation on).
 * - a stdout sink standing in for serial0 TX. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ax/console.h>
#include <ax/console_start.h>
#include <ax/kbd.h>

static const char *serial_script = "echo ser\r\x04" "echo back\r";
static size_t spos;
/* e c h o <sp> k b Enter, each as make then break (set 1) */
static const uint8_t kb_script[] = { 0x12,0x92, 0x2E,0xAE, 0x23,0xA3, 0x18,0x98, 0x39,0xB9,
	0x25,0xA5, 0x30,0xB0, 0x1C,0x9C };
static int grace = 200;

/* Phases, one step per fake-UART service call:
 * 0 serial script (shell consumes) -> 1 claim -> 2 type "claimme\r" while claimed (a fake tty
 * must receive it; the shell must NOT run it) -> 3 release -> 4 "echo after\r" (shell is
 * back) -> 5 keyboard scancodes -> 6 grace, exit. */
static int phase, wait_calls;
static const char *claimed_script = "claimme\r";
static size_t cpos;
static const char *after_script = "echo after\r";
static size_t apos;
static char got[64]; static size_t ngot;

static uint8_t q[64]; static int qn, qr;
static uint8_t sim_inb(uint16_t p)
{
	if (p == 0x64) return qr < qn ? 0x01 : 0;
	return qr < qn ? q[qr++] : 0;
}
static void sim_outb(uint16_t p, uint8_t v) { if (p == 0x64 && v == 0x20) q[qn++] = 0x40; }
static const struct ax_i8042_io sim_io = { sim_inb, sim_outb };

static size_t feed(const char *scr, size_t *pos)
{
	uint8_t c = (uint8_t)scr[(*pos)++];
	return ax_console_input_push(AX_CONIN_SERIAL, &c, 1);
}

size_t ax_serial_console_rx_service(void)
{
	switch (phase) {
	case 0:
		if (serial_script[spos]) return feed(serial_script, &spos);
		if (++wait_calls < 40) return 0;	/* let the shell finish "back" */
		phase = 1; wait_calls = 0;
		return 0;
	case 1:
		if (ax_console_input_claim() != 0) { puts("[host driver: claim FAILED]"); exit(1); }
		puts("\n[host driver: console input claimed]");
		phase = 2;
		return 0;
	case 2:
		if (claimed_script[cpos]) return feed(claimed_script, &cpos);
		/* the fake tty is the claimer: it reads the rings */
		{
			uint8_t c;
			while (ax_console_read(&c, 1, AX_CREAD_NONBLOCK) > 0 && ngot < sizeof got - 1) got[ngot++] = (char)c;
		}
		if (++wait_calls < 60) return 0;	/* time for a wrongly running shell to react */
		got[ngot] = 0;
		for (size_t i = 0; i < ngot; i++) if (got[i] == '\r') got[i] = '$';
		printf("[host driver: claimer received \"%s\"]\n", got);
		ax_console_input_release();
		puts("[host driver: console input released]");
		phase = 3; wait_calls = 0;
		return 0;
	case 3:
		if (++wait_calls < 20) return 0;	/* shell restarts and prints a prompt */
		phase = 4;
		return 0;
	case 4:
		if (after_script[apos]) return feed(after_script, &apos);
		phase = 5;
		return 0;
	case 5:
		for (size_t i = 0; i < sizeof kb_script; i++) q[qn++] = kb_script[i];
		phase = 6;
		return 0;
	default:
		if (--grace == 0) {
			puts("\n[host driver: scripts consumed]");
			exit(0);
		}
		return 0;
	}
}

static void w(struct ax_console_sink *s, const char *b, size_t n) { (void)s; fwrite(b, 1, n, stdout); }
static struct ax_console_sink ser = { .name = "stdout", .flags = AX_CSINK_SERIAL, .write = w };
__attribute__((constructor)) static void boot(void)
{
	ax_console_init(); ax_console_register(&ser);
	ax_console_start_kbd_io = &sim_io;
}
