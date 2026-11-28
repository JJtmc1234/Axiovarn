/* SPDX-License-Identifier: MIT */
/* Host unit test for serial.c with a fake port bus. Run: tests/serial/run.sh
 * Proves: register programming sequence, CRLF translation, THRE polling,
 * bounded spin. Does NOT prove real UART/QEMU behaviour. */
#include <stdio.h>
#include <string.h>
#include <ax/serial.h>
#include "../host/nocore.h"   /* constructor: non-dumpable before main (no core dump popups) */

static struct { unsigned short port; unsigned char v; } log_[4096];
static int nlog, lsr_ready = 1, lsr_reads;

void outb(unsigned short port, unsigned char v) { log_[nlog].port = port; log_[nlog].v = v; nlog++; }
unsigned char inb(unsigned short port)
{
    if (port == 0x3FD) { lsr_reads++; return lsr_ready ? 0x20 : 0; }
    return 0;
}

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void data(char *out)
{
    int n = 0;
    for (int i = 0; i < nlog; i++) if (log_[i].port == 0x3F8) out[n++] = log_[i].v;
    out[n] = 0;
}

int main(void)
{
    char buf[64];
    serial_init();
    CHECK(nlog == 7);
    CHECK(log_[0].port == 0x3F9 && log_[0].v == 0x00);   /* IER off */
    CHECK(log_[1].port == 0x3FB && log_[1].v == 0x80);   /* DLAB on */
    CHECK(log_[2].port == 0x3F8 && log_[2].v == 0x01);   /* divisor lo = 1 */
    CHECK(log_[3].port == 0x3F9 && log_[3].v == 0x00);   /* divisor hi = 0 */
    CHECK(log_[4].port == 0x3FB && log_[4].v == 0x03);   /* 8N1, DLAB off */
    CHECK(log_[5].port == 0x3FA && log_[5].v == 0xC7);   /* FIFO */
    CHECK(log_[6].port == 0x3FC && log_[6].v == 0x0B);   /* MCR */

    nlog = 0; serial_puts("a\nb"); data(buf);
    CHECK(strcmp(buf, "a\r\nb") == 0);
    nlog = 0; serial_puts(0); CHECK(nlog == 0);
    nlog = 0; serial_puts(""); CHECK(nlog == 0);

    nlog = 0; lsr_ready = 0; lsr_reads = 0;
    serial_putc('x');   /* must terminate, then still write */
    CHECK(lsr_reads == 100000 && nlog == 1);

    nlog = 0; lsr_ready = 1; lsr_reads = 0;
    serial_putc('\xff'); data(buf);
    CHECK((unsigned char)buf[0] == 0xFF && lsr_reads == 1);

    puts(fails ? "serial host test: FAILED" : "serial host test: PASS");
    return fails != 0;
}
