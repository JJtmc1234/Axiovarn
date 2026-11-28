/* SPDX-License-Identifier: MIT */
/* HOST-ONLY test of ax_console_poll_input() (tests/console/run-poll-host.sh). Not kernel code.
 * Fake UART (ax_serial_console_rx_service) and fake i8042 behind ax_console_start_kbd_io.
 * Bytes must reach the rings through the poll call alone: no ax_console_start(), no shell. */
#include <stdio.h>
#include <string.h>
#include <ax/console.h>
#include <ax/console_start.h>
#include <ax/kbd.h>
#include <ax/inring.h>

static int uart_calls, uart_budget;
static const char *uart_data = "ser";
static size_t upos;
size_t ax_serial_console_rx_service(void)
{
	size_t n = 0;
	uart_calls++;
	while (uart_budget > 0 && uart_data[upos]) {
		uint8_t c = (uint8_t)uart_data[upos++];
		n += ax_console_input_push(AX_CONIN_SERIAL, &c, 1);
		uart_budget--;
	}
	return n;
}

static uint8_t q[64]; static int qn, qr, init_done, ctl_reads;
static uint8_t sim_inb(uint16_t p)
{
	if (p == 0x64) return qr < qn ? 0x01 : 0;
	ctl_reads++;
	return qr < qn ? q[qr++] : 0;
}
static void sim_outb(uint16_t p, uint8_t v) { if (p == 0x64 && v == 0x20) { q[qn++] = 0x40; init_done++; } }
static const struct ax_i8042_io sim_io = { sim_inb, sim_outb };

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static size_t drain(enum ax_conin_src s, char *buf, size_t n)
{
	size_t k = ax_conin_read_src(s, buf, n - 1);
	buf[k] = 0;
	return k;
}

int main(void)
{
	char b[32];

	ax_console_init();
	ax_console_start_kbd_io = &sim_io;
	/* 1: poll before ax_console_start() ever ran, nothing pending: harmless */
	ax_console_poll_input();
	CHECK(uart_calls == 1);
	CHECK(init_done == 1);			/* keyboard set up lazily by the first poll */
	CHECK(ax_conin_avail() == 0);
	/* 2: serial bytes arrive in the serial ring by polling only */
	uart_budget = 3;
	ax_console_poll_input();
	CHECK(drain(AX_CONIN_SERIAL, b, sizeof b) == 3 && !strcmp(b, "ser"));
	/* 3: i8042 scancodes (set 1: 'k' 'b' make+break) arrive in the keyboard ring */
	{ static const uint8_t sc[] = { 0x25, 0xA5, 0x30, 0xB0 }; memcpy(q + qn, sc, 4); qn += 4; }
	ax_console_poll_input();
	CHECK(drain(AX_CONIN_KBD, b, sizeof b) == 2 && !strcmp(b, "kb"));
	CHECK(init_done == 1);			/* controller is initialised only once */
	/* 4: bounded and repeatable: many polls with nothing pending return and add nothing */
	for (int i = 0; i < 1000; i++) ax_console_poll_input();
	CHECK(ax_conin_avail() == 0);
	CHECK(uart_calls == 1003);
	/* 5: a full burst larger than one pass is still delivered, across polls */
	{ static const uint8_t sc[] = { 0x1E, 0x9E, 0x1E, 0x9E, 0x1E, 0x9E }; memcpy(q + qn, sc, 6); qn += 6; }
	ax_console_poll_input();
	CHECK(drain(AX_CONIN_KBD, b, sizeof b) == 3 && !strcmp(b, "aaa"));
	/* 6: an input claim does not stop the producers (the claimer reads the rings) */
	CHECK(ax_console_input_claim() == 0);
	uart_data = "xy"; upos = 0; uart_budget = 2;
	ax_console_poll_input();
	CHECK(drain(AX_CONIN_SERIAL, b, sizeof b) == 2 && !strcmp(b, "xy"));
	ax_console_input_release();
	puts(fails ? "poll host test: FAIL" : "poll host test: 6 groups pass");
	return fails != 0;
}
