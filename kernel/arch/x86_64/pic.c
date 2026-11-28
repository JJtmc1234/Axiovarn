/* SPDX-License-Identifier: GPL-3.0-only */
/* Legacy 8259 PIC: remap to vectors 32..47, mask everything, handle spurious IRQs.
 * Owner: L04-W04 (T006). Uses inb/outb from ax/cpu.h. */
#include "pic.h"
#include <ax/cpu.h>

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

#define ICW1_INIT  0x10
#define ICW1_ICW4  0x01
#define ICW4_8086  0x01
#define OCW3_READ_ISR 0x0B
#define PIC_EOI    0x20

static volatile uint64_t spurious_count;

/* Old hardware needs a short delay between PIC writes; port 0x80 is the
 * traditional unused "POST code" port. */
static inline void io_wait(void) { outb(0x80, 0); }

void ax_pic_disable(void)
{
    /* ICW1: start init, expect ICW4 */
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    /* ICW2: vector offsets */
    outb(PIC1_DATA, AX_PIC_VECTOR_BASE);   io_wait();
    outb(PIC2_DATA, AX_PIC_VECTOR_SLAVE);  io_wait();
    /* ICW3: slave on master IRQ2; slave cascade identity 2 */
    outb(PIC1_DATA, 1 << 2); io_wait();
    outb(PIC2_DATA, 2);      io_wait();
    /* ICW4: 8086 mode */
    outb(PIC1_DATA, ICW4_8086); io_wait();
    outb(PIC2_DATA, ICW4_8086); io_wait();
    /* OCW1: mask all lines */
    outb(PIC1_DATA, 0xFF); io_wait();
    outb(PIC2_DATA, 0xFF); io_wait();
}

static uint8_t pic_read_isr(uint16_t cmd_port)
{
    outb(cmd_port, OCW3_READ_ISR);
    return inb(cmd_port);
}

int ax_pic_handle_spurious(uint8_t vector)
{
    if (vector == AX_PIC_SPURIOUS_MASTER) {
        /* Real IRQ7 sets ISR bit 7 on the master. Clear => spurious: no EOI. */
        if (pic_read_isr(PIC1_CMD) & 0x80)
            return 0;
        spurious_count++;
        return 1;
    }
    if (vector == AX_PIC_SPURIOUS_SLAVE) {
        if (pic_read_isr(PIC2_CMD) & 0x80)
            return 0;
        /* Slave spurious: the master still saw the cascade line (IRQ2) fire,
         * so the master (and only the master) needs an EOI. */
        outb(PIC1_CMD, PIC_EOI);
        spurious_count++;
        return 1;
    }
    return 0;
}

void ax_pic_spurious_irq(struct ax_regs *regs, void *arg)
{
    (void)arg;
    ax_pic_handle_spurious((uint8_t)regs->vector);
}

uint64_t ax_pic_spurious_count(void)
{
    return spurious_count;
}
