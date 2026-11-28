/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_core.h - controller state and the interface between the three xHCI slices (internal to kernel/drivers/usb).
 *   W05 (xhci_core.c): find, reset, DCBAA and scratchpads, start/halt. Owns this header.
 *   W06 (xhci_ring.c): xhci_rings_init / xhci_rings_free, command and event rings.
 *   W07 (xhci_port.c): xhci_enumerate_ports and the two public accessors.
 * Register access always goes through the accessors below (byte offsets from the BAR base), never through raw
 * pointers, so host tests can substitute a model of the controller (ax/xhci_hw.h). */
#ifndef XHCI_CORE_H
#define XHCI_CORE_H
#include <ax/types.h>
#include <ax/io.h>
#include <ax/delay.h>
#include <ax/pci.h>
#include <ax/xhci_hw.h>
#include "xhci_regs.h"

struct ax_xhci {
    /* access */
    const struct ax_pci_dev *pci;
    volatile u8 *mmio;                  /* mapped BAR0 (kernel); unused when hw is set */
    u32 mmio_len;                       /* bytes reachable from the BAR base; every offset is checked against it */
    const struct ax_xhci_hw *hw;        /* NULL in the kernel; a model in host tests */
    /* capability data, filled by xhci_core_setup */
    u16 hci_version;
    u32 op_off, rt_off, db_off;         /* byte offsets from the BAR base */
    u8 max_slots;                       /* HCSPARAMS1 MaxSlots (hardware maximum) */
    u8 max_slots_en;                    /* what we program into CONFIG; slot ids are 1..max_slots_en */
    u8 max_ports;
    u16 max_intrs;
    bool ac64;                          /* HCCPARAMS1.AC64: false means all DMA memory must be below 4 GiB */
    bool ctx64;                         /* HCCPARAMS1.CSZ: 64-byte contexts */
    u32 ctx_size;                       /* 32 or 64; device context = 32 * ctx_size, input context = 33 * ctx_size */
    u32 page_size;                      /* 4096 (the only size supported) */
    u32 scratch_count;
    /* memory owned by the core (freed by xhci_core_teardown) */
    u64 *dcbaa;  u64 dcbaa_phys;  size_t dcbaa_size;
    u64 *scratch_arr;  u64 scratch_arr_phys;  size_t scratch_arr_size;
    void *scratch_bufs;  u64 scratch_bufs_phys;  size_t scratch_bufs_size;
    /* owned by W06; the core never looks inside */
    void *rings;
    u8 state;                           /* XHCI_ST_* */
    bool mapped;                        /* mmio came from ax_pci_map_bar and must be unmapped */
    int init_rc;                        /* status ax_xhci_init reports on a repeat call */
};

enum { XHCI_ST_NONE = 0, XHCI_ST_SETUP = 1, XHCI_ST_RUNNING = 2, XHCI_ST_FAILED = 3 };

/* ---- register access (byte offsets from the BAR base) ---- */
static inline u32 xhci_rd32(struct ax_xhci *x, u32 off)
{
    if (x->hw)
        return (u32)x->hw->read(x->hw->ctx, off, 4);
    return readl(x->mmio + off);
}
static inline void xhci_wr32(struct ax_xhci *x, u32 off, u32 v)
{
    if (x->hw)
        x->hw->write(x->hw->ctx, off, 4, v);
    else
        writel(v, x->mmio + off);
}
/* 64-bit registers (CRCR, DCBAAP, ERSTBA, ERDP): two 32-bit writes, low dword first. */
static inline void xhci_wr64(struct ax_xhci *x, u32 off, u64 v)
{
    xhci_wr32(x, off, (u32)v);
    xhci_wr32(x, off + 4, (u32)(v >> 32));
}
static inline void xhci_delay_us(struct ax_xhci *x, u32 us)
{
    if (x->hw)
        x->hw->delay_us(x->hw->ctx, us);
    else
        ax_udelay(us);
}
#define XHCI_MS(n) ((u32)(n) * 1000u)

/* Bounded poll: true when (read & mask) == val before timeout_us has passed. Never loops forever: the step is
 * 100 us (at least one try). A register that reads all ones means the device is gone: that returns false at once. */
bool xhci_wait32(struct ax_xhci *x, u32 off, u32 mask, u32 val, u32 timeout_us);

static inline u32 xhci_portsc_off(const struct ax_xhci *x, int port0)
{
    return x->op_off + XHCI_OP_PORTSC_BASE + XHCI_OP_PORT_STRIDE * (u32)port0;
}
static inline u32 xhci_portsc_rd(struct ax_xhci *x, int port0)
{
    return xhci_rd32(x, xhci_portsc_off(x, port0));
}
/* Read-modify-write of PORTSC that is safe against its write-1 bits: keeps PLS, PP, PIC and the wake enables,
 * never writes PED, PR, WPR or LWS back from the read, and acknowledges only the change bits in ack_w1c.
 * set_bits is OR-ed in after masking (PR, WPR and similar strobes go here). */
void xhci_portsc_update(struct ax_xhci *x, int port0, u32 set_bits, u32 ack_w1c);

static inline void xhci_ring_doorbell(struct ax_xhci *x, u32 slot, u32 target)
{
    xhci_wr32(x, x->db_off + 4u * slot, target);
}

/* ---- core API (W05) ---- */
/* Find the first xHCI (class 0c0330), enable memory and bus master, map BAR0 once. Fills x->pci, mmio,
 * mmio_len. Returns 0, AX_XHCI_NONE (1) if there is no controller, or a negative error. */
int xhci_find(struct ax_xhci *x);
/* Needs x->hw or x->mmio plus mmio_len. Reads and validates the capability registers, takes the controller from
 * the BIOS (bounded), resets it, allocates DCBAA and scratchpads, programs CONFIG and DCBAAP. The controller is
 * left halted: no rings, RS = 0. On failure everything allocated here is freed. 0 or negative. */
int xhci_core_setup(struct ax_xhci *x);
/* Set RS and wait (bounded) for HCH to clear. Call after rings are programmed. */
int xhci_start(struct ax_xhci *x);
/* Clear RS and wait (bounded) for HCH. Idempotent. */
int xhci_halt(struct ax_xhci *x);
/* Halt, then free what xhci_core_setup allocated and unmap BAR0. Call xhci_rings_free first. Idempotent. */
void xhci_core_teardown(struct ax_xhci *x);
/* Full teardown in the only safe order: xhci_ports_free (needs the rings, so before them), halt, xhci_rings_free,
 * xhci_core_teardown. Idempotent. */
void xhci_shutdown(struct ax_xhci *x);
/* setup, rings, start, enumerate, with cleanup on failure. x must have been through xhci_find (or have hw and
 * mmio_len set by a test). 0 or negative. */
int xhci_bringup(struct ax_xhci *x);

/* ---- slice hooks (weak no-op defaults live in xhci_core.c; the owner's strong definition overrides) ---- */
int  xhci_rings_init(struct ax_xhci *x, u32 cmd_trbs, u32 ev_trbs);   /* W06: 0 or negative, one log line */
void xhci_rings_free(struct ax_xhci *x);                              /* W06: x->rings = NULL afterwards */
/* W07: returns the number of ports where a device was attached but enumeration failed (0 = all good, also when
 * nothing is attached), or -1 if the controller itself is unusable (halted, HSE). An empty port is not an error. */
int  xhci_enumerate_ports(struct ax_xhci *x);
void xhci_ports_free(struct ax_xhci *x);                              /* W07: Disable Slot (best effort), free per-device memory; safe twice */
#endif
