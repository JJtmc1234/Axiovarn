/* SPDX-License-Identifier: GPL-3.0-only */
/* 16550 UART driver for COM1. Freestanding, polling, no interrupts. */
#include <ax/serial.h>

#define COM1        0x3F8
#define REG_DATA    0   /* RBR/THR, or divisor low when DLAB=1 */
#define REG_IER     1   /* interrupt enable, or divisor high when DLAB=1 */
#define REG_FCR     2   /* FIFO control (write) */
#define REG_LCR     3   /* line control */
#define REG_MCR     4   /* modem control */
#define REG_LSR     5   /* line status */

#define LCR_8N1     0x03
#define LCR_DLAB    0x80
#define FCR_ENABLE_CLEAR_14 0xC7 /* enable FIFO, clear rx/tx, 14-byte trigger */
#define MCR_DTR_RTS_OUT2 0x0B    /* DTR, RTS, OUT2 */
#define LSR_THRE    0x20 /* transmit holding register empty */

#define BAUD_DIVISOR 1 /* 115200 / 115200 */

/* Bounded spin so a missing or dead UART can never hang the kernel. */
#define TX_SPIN_LIMIT 100000u

#ifdef AX_SERIAL_HOST_TEST
/* Host unit test only: port I/O is provided by tests/serial/host_test.c. */
void outb(unsigned short port, unsigned char v);
unsigned char inb(unsigned short port);
#else
static inline void outb(unsigned short port, unsigned char v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline unsigned char inb(unsigned short port)
{
    unsigned char v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
#endif

void serial_init(void)
{
    outb(COM1 + REG_IER, 0x00);              /* no interrupts */
    outb(COM1 + REG_LCR, LCR_DLAB);          /* expose divisor latch */
    outb(COM1 + REG_DATA, BAUD_DIVISOR & 0xFF);
    outb(COM1 + REG_IER, (BAUD_DIVISOR >> 8) & 0xFF);
    outb(COM1 + REG_LCR, LCR_8N1);           /* 8 bits, no parity, 1 stop; DLAB off */
    outb(COM1 + REG_FCR, FCR_ENABLE_CLEAR_14);
    outb(COM1 + REG_MCR, MCR_DTR_RTS_OUT2);
}

void serial_putc(char c)
{
    unsigned int spin = TX_SPIN_LIMIT;
    while (!(inb(COM1 + REG_LSR) & LSR_THRE) && --spin)
        ;
    outb(COM1 + REG_DATA, (unsigned char)c);
}

void serial_puts(const char *s)
{
    if (!s)
        return;
    for (; *s; s++) {
        if (*s == '\n')
            serial_putc('\r');
        serial_putc(*s);
    }
}
