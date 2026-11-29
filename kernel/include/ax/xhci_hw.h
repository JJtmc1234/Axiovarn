/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/xhci_hw.h - register access hooks for the xHCI core (T031 slice B).
 *
 * In the kernel `hw` stays NULL and the core reads and writes the mapped BAR with readl/writel and waits with
 * ax_udelay. Host tests set it, so a software model of the controller sees every register access and owns the
 * clock. Offsets are bytes from the BAR base (capability, operational, runtime and doorbell registers share one
 * flat space). The core only uses widths 4 (and never 8: 64-bit registers are written as two 32-bit halves,
 * low dword first, which the xHCI spec allows). */
#ifndef AX_XHCI_HW_H
#define AX_XHCI_HW_H
#include <stdint.h>

struct ax_xhci_hw {
    uint64_t (*read)(void *ctx, uint32_t off, uint8_t width);
    void (*write)(void *ctx, uint32_t off, uint8_t width, uint64_t val);
    void (*delay_us)(void *ctx, uint32_t us);   /* every bounded wait loops on this */
    uint64_t (*now_us)(void *ctx);              /* optional (may be NULL); the core does not depend on it */
    void *ctx;
};
#endif
