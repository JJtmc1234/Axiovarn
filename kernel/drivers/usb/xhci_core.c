/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_core.c - xHCI probe, reset and memory setup (T031 slice B, W05).
 *
 * Order: find (PCI class 0c0330) -> read and validate capability registers -> BIOS handoff -> halt and reset
 * (HCRST, CNR, HCH) -> allocate DCBAA and scratchpads -> program CONFIG and DCBAAP. The controller is left
 * halted for the ring layer (W06). Every wait is bounded, every failing step logs exactly one "xhci:" line and
 * returns an error, and nothing here panics or spins without a limit.
 *
 * Handoff policy: if the BIOS does not release the controller within one second we log it and take over
 * anyway (clear the BIOS-owned bit), as other kernels do, because refusing would leave a working
 * controller unusable. */
#include <ax/xhci.h>
#include <ax/dma.h>
#include <ax/mmio.h>
#include <ax/pci.h>
#include <ax/printk.h>
#include <ax/string.h>
#include "xhci_core.h"

#define XHCI_WAIT_STEP_US   100u
#define XHCI_T_CNR_US       XHCI_MS(1000)
#define XHCI_T_HALT_US      XHCI_MS(100)
#define XHCI_T_RESET_US     XHCI_MS(1000)
#define XHCI_T_RUN_US       XHCI_MS(100)
#define XHCI_T_HANDOFF_US   XHCI_MS(1000)
#define XHCI_XECP_MAX_STEPS 64u
#define XHCI_MAX_BAR_BYTES  (1u << 20)   /* a 64 KiB BAR is typical; refuse absurd sizes before mapping */
#define XHCI_RING_TRBS      64u

bool xhci_wait32(struct ax_xhci *x, u32 off, u32 mask, u32 val, u32 timeout_us)
{
    u32 n = timeout_us / XHCI_WAIT_STEP_US + 1u, i;

    for (i = 0; i < n; i++) {
        u32 v = xhci_rd32(x, off);
        if (v == 0xFFFFFFFFu)
            return false;                 /* device gone */
        if ((v & mask) == val)
            return true;
        xhci_delay_us(x, XHCI_WAIT_STEP_US);
    }
    return false;
}

void xhci_portsc_update(struct ax_xhci *x, int port0, u32 set_bits, u32 ack_w1c)
{
    u32 off = xhci_portsc_off(x, port0);
    u32 v = xhci_rd32(x, off);

    xhci_wr32(x, off, (v & XHCI_PORTSC_PRESERVE) | set_bits | (ack_w1c & XHCI_PORTSC_CHANGE));
}

/* ---- slice hook defaults: weak, so the owning slice's strong definition wins at link time ---- */
__attribute__((weak)) int xhci_rings_init(struct ax_xhci *x, u32 cmd_trbs, u32 ev_trbs)
{
    (void)x; (void)cmd_trbs; (void)ev_trbs;
    printk("xhci: ring layer not built in\n");
    return -1;
}
__attribute__((weak)) void xhci_rings_free(struct ax_xhci *x) { (void)x; }
/* Loud default: a build without xhci_port.c must not report a working controller with zero ports. */
__attribute__((weak)) int xhci_enumerate_ports(struct ax_xhci *x)
{
    (void)x;
    printk("xhci: port layer not built in\n");
    return -1;
}
__attribute__((weak)) void xhci_ports_free(struct ax_xhci *x) { (void)x; }

/* ---- find ---- */
int xhci_find(struct ax_xhci *x)
{
    const struct ax_pci_dev *d = ax_pci_find_class(0x0c0330u, 0xFFFFFFu, 0);
    const struct ax_pci_bar *b;
    void *m;

    if (!d)
        return AX_XHCI_NONE;
    b = &d->bar[0];
    if (b->type != AX_PCI_BAR_MEM32 && b->type != AX_PCI_BAR_MEM64) {
        printk("xhci: %02x:%02x.%x BAR0 is not a memory BAR\n", (u32)d->addr.bus, (u32)d->addr.dev, (u32)d->addr.fn);
        return -1;
    }
    if (b->base == 0 || b->size < 0x40 || b->size > XHCI_MAX_BAR_BYTES) {
        printk("xhci: %02x:%02x.%x BAR0 unusable (base %llx size %llx)\n", (u32)d->addr.bus, (u32)d->addr.dev,
               (u32)d->addr.fn, (unsigned long long)b->base, (unsigned long long)b->size);
        return -1;
    }
    if (ax_pci_enable(d, AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER) != 0) {
        printk("xhci: cannot enable memory space and bus master\n");
        return -1;
    }
    m = ax_pci_map_bar(d, 0);
    if (!m) {
        printk("xhci: cannot map BAR0\n");
        return -1;
    }
    x->pci = d;
    x->mmio = m;
    x->mmio_len = (u32)b->size;
    x->mapped = true;
    return 0;
}

/* ---- setup ---- */
static bool in_range(const struct ax_xhci *x, u64 off, u64 len)
{
    return off + len <= (u64)x->mmio_len;
}

static void legacy_handoff(struct ax_xhci *x, u32 hcc1)
{
    u32 off = XHCI_HCC1_XECP(hcc1) * 4u, steps;

    if (XHCI_HCC1_XECP(hcc1) == 0)
        return;
    for (steps = 0; steps < XHCI_XECP_MAX_STEPS; steps++) {
        u32 hdr, next;

        if (!in_range(x, off, 8)) {
            printk("xhci: extended capability pointer 0x%x is outside the BAR, handoff skipped\n", off);
            return;
        }
        hdr = xhci_rd32(x, off);
        if (hdr == 0xFFFFFFFFu) {
            printk("xhci: extended capability list reads all ones, handoff skipped\n");
            return;
        }
        if (XHCI_XCAP_ID(hdr) == XHCI_XCAP_LEGACY) {
            if (hdr & XHCI_LEGSUP_BIOS) {
                xhci_wr32(x, off, hdr | XHCI_LEGSUP_OS);
                if (!xhci_wait32(x, off, XHCI_LEGSUP_BIOS, 0, XHCI_T_HANDOFF_US)) {
                    printk("xhci: BIOS did not release the controller within 1 s, taking it over\n");
                    xhci_wr32(x, off, (xhci_rd32(x, off) & ~XHCI_LEGSUP_BIOS) | XHCI_LEGSUP_OS);
                }
            }
            /* no SMIs from the BIOS from now on; acknowledge any that are pending */
            xhci_wr32(x, off + 4, (xhci_rd32(x, off + 4) & XHCI_LEGCTL_KEEP) | XHCI_LEGCTL_EVENTS);
            return;
        }
        next = XHCI_XCAP_NEXT(hdr);
        if (next == 0)
            return;
        off += next * 4u;
    }
    printk("xhci: extended capability list longer than %u entries (loop?), handoff skipped\n", XHCI_XECP_MAX_STEPS);
}

int xhci_halt(struct ax_xhci *x)
{
    u32 cmd = xhci_rd32(x, x->op_off + XHCI_OP_USBCMD);

    if (cmd == 0xFFFFFFFFu) {
        printk("xhci: controller not responding (reads all ones)\n");
        return -1;
    }
    if (cmd & XHCI_CMD_RS)
        xhci_wr32(x, x->op_off + XHCI_OP_USBCMD, cmd & ~XHCI_CMD_RS);
    if (!xhci_wait32(x, x->op_off + XHCI_OP_USBSTS, XHCI_STS_HCH, XHCI_STS_HCH, XHCI_T_HALT_US)) {
        printk("xhci: controller did not halt (HCH stays clear)\n");
        return -1;
    }
    return 0;
}

static int reset_controller(struct ax_xhci *x)
{
    u32 sts = x->op_off + XHCI_OP_USBSTS, cmd = x->op_off + XHCI_OP_USBCMD;

    if (!xhci_wait32(x, sts, XHCI_STS_CNR, 0, XHCI_T_CNR_US)) {
        printk("xhci: controller not ready before reset (CNR stays set)\n");
        return -1;
    }
    if (xhci_halt(x) != 0)
        return -1;
    xhci_wr32(x, cmd, XHCI_CMD_HCRST);
    if (!xhci_wait32(x, cmd, XHCI_CMD_HCRST, 0, XHCI_T_RESET_US)) {
        printk("xhci: HCRST did not clear\n");
        return -1;
    }
    if (!xhci_wait32(x, sts, XHCI_STS_CNR, 0, XHCI_T_CNR_US)) {
        printk("xhci: controller not ready after reset (CNR stays set)\n");
        return -1;
    }
    if (!xhci_wait32(x, sts, XHCI_STS_HCH, XHCI_STS_HCH, XHCI_T_HALT_US)) {
        printk("xhci: controller not halted after reset (HCH stays clear)\n");
        return -1;
    }
    return 0;
}

/* Make sure the controller can no longer DMA through DCBAAP before its memory goes back. Halt first; if that
 * fails try one more HCRST. Returns true when the controller is known to be stopped (HCH set). */
static bool quiesce(struct ax_xhci *x)
{
    u32 cmd = x->op_off + XHCI_OP_USBCMD, sts = x->op_off + XHCI_OP_USBSTS;

    if (xhci_halt(x) == 0)
        return true;
    xhci_wr32(x, cmd, XHCI_CMD_HCRST);
    return xhci_wait32(x, cmd, XHCI_CMD_HCRST, 0, XHCI_T_RESET_US) &&
           xhci_wait32(x, sts, XHCI_STS_CNR, 0, XHCI_T_CNR_US) &&
           xhci_wait32(x, sts, XHCI_STS_HCH, XHCI_STS_HCH, XHCI_T_HALT_US);
}

void xhci_core_teardown(struct ax_xhci *x)
{
    bool dma_live = x->state == XHCI_ST_SETUP || x->state == XHCI_ST_RUNNING;
    bool leak = false;

    if (dma_live) {
        if (quiesce(x)) {
            xhci_wr64(x, x->op_off + XHCI_OP_DCBAAP, 0);   /* the controller must not point at freed memory */
            xhci_wr32(x, x->op_off + XHCI_OP_CONFIG, 0);
        } else {
            leak = true;
            printk("xhci: controller did not stop, leaking %u bytes of DMA memory instead of freeing it\n",
                   (u32)(x->dcbaa_size + x->scratch_arr_size + x->scratch_bufs_size));
        }
    }
    if (!leak) {
        if (x->scratch_bufs)
            ax_dma_free(x->scratch_bufs, x->scratch_bufs_size);
        if (x->scratch_arr)
            ax_dma_free(x->scratch_arr, x->scratch_arr_size);
        if (x->dcbaa)
            ax_dma_free(x->dcbaa, x->dcbaa_size);
    }
    x->scratch_bufs = NULL; x->scratch_arr = NULL; x->dcbaa = NULL;
    x->scratch_bufs_size = x->scratch_arr_size = x->dcbaa_size = 0;
    if (x->mapped && x->mmio) {
        ax_mmio_unmap((void *)(uintptr_t)x->mmio, x->mmio_len);
        x->mapped = false;
        x->mmio = NULL;
    }
    x->state = XHCI_ST_NONE;
}

static int alloc_memory(struct ax_xhci *x)
{
    u32 flags = x->ac64 ? 0u : AX_DMA_32BIT;
    uint64_t phys = 0, bus;

    x->dcbaa_size = ((size_t)x->max_slots_en + 1u) * 8u;
    x->dcbaa = ax_dma_alloc_flags(x->dcbaa_size, 64, flags, &phys);
    if (!x->dcbaa) {
        x->dcbaa_size = 0;
        printk("xhci: out of DMA memory for the device context array\n");
        return -1;
    }
    x->dcbaa_phys = phys;
    if ((phys & 63u) || ((phys & 4095u) + x->dcbaa_size) > 4096u) {
        printk("xhci: DMA allocator broke the DCBAA alignment contract\n");
        return -1;
    }
    if (x->scratch_count) {
        uint64_t bufs_phys = 0, arr_phys = 0, i;

        x->scratch_arr_size = (size_t)x->scratch_count * 8u;
        /* 64-byte alignment is the minimum; a page-aligned array also satisfies any page-boundary rule */
        x->scratch_arr = ax_dma_alloc_flags(x->scratch_arr_size, x->page_size, flags, &arr_phys);
        if (!x->scratch_arr) {
            x->scratch_arr_size = 0;
            printk("xhci: out of DMA memory for the scratchpad array\n");
            return -1;
        }
        x->scratch_arr_phys = arr_phys;
        x->scratch_bufs_size = (size_t)x->scratch_count * x->page_size;
        x->scratch_bufs = ax_dma_alloc_flags(x->scratch_bufs_size, x->page_size, flags, &bufs_phys);
        if (!x->scratch_bufs) {
            x->scratch_bufs_size = 0;
            printk("xhci: out of DMA memory for %u scratchpad pages\n", x->scratch_count);
            return -1;
        }
        x->scratch_bufs_phys = bufs_phys;
        if ((arr_phys & (x->page_size - 1u)) || (bufs_phys & (x->page_size - 1u))) {
            printk("xhci: DMA allocator broke the scratchpad alignment contract\n");
            return -1;
        }
        for (i = 0; i < x->scratch_count; i++)
            x->scratch_arr[i] = ax_phys_to_bus(bufs_phys + i * x->page_size);
        x->dcbaa[0] = ax_phys_to_bus(arr_phys);
    }
    bus = ax_phys_to_bus(x->dcbaa_phys);
    if (!x->ac64 && (bus >> 32)) {
        printk("xhci: controller has no 64-bit addressing but DCBAA is above 4 GiB\n");
        return -1;
    }
    return 0;
}

int xhci_core_setup(struct ax_xhci *x)
{
    u32 w, hcs1, hcs2, hcc1, dboff, rtsoff, cap_len, ps, cfg;

    x->state = XHCI_ST_FAILED;
    w = xhci_rd32(x, XHCI_CAP_LEN_VER);
    if (w == 0xFFFFFFFFu || w == 0) {
        printk("xhci: capability registers read %s, no controller behind BAR0\n", w ? "all ones" : "zero");
        return -1;
    }
    cap_len = w & 0xFFu;
    x->hci_version = (u16)(w >> 16);
    hcs1 = xhci_rd32(x, XHCI_CAP_HCSPARAMS1);
    hcs2 = xhci_rd32(x, XHCI_CAP_HCSPARAMS2);
    hcc1 = xhci_rd32(x, XHCI_CAP_HCCPARAMS1);
    dboff = xhci_rd32(x, XHCI_CAP_DBOFF) & ~3u;
    rtsoff = xhci_rd32(x, XHCI_CAP_RTSOFF) & ~0x1Fu;

    x->max_slots = (u8)XHCI_HCS1_SLOTS(hcs1);
    x->max_ports = (u8)XHCI_HCS1_PORTS(hcs1);
    x->max_intrs = (u16)XHCI_HCS1_INTRS(hcs1);
    x->ac64 = (hcc1 & XHCI_HCC1_AC64) != 0;
    x->ctx64 = (hcc1 & XHCI_HCC1_CSZ) != 0;
    x->ctx_size = x->ctx64 ? 64u : 32u;
    x->page_size = 4096u;
    x->scratch_count = XHCI_HCS2_SCRATCH(hcs2);
    x->max_slots_en = x->max_slots;
    x->op_off = cap_len;
    x->rt_off = rtsoff;
    x->db_off = dboff;

    if (cap_len < XHCI_CAP_MIN_LEN || (cap_len & 3u) || !in_range(x, cap_len, 0x40)) {
        printk("xhci: bad CAPLENGTH 0x%x (BAR is 0x%x bytes)\n", cap_len, x->mmio_len);
        return -1;
    }
    if (x->max_slots == 0 || x->max_ports == 0 || x->max_intrs == 0) {
        printk("xhci: capability registers report no slots, ports or interrupters (HCSPARAMS1=%08x)\n", hcs1);
        return -1;
    }
    if (!in_range(x, (u64)x->op_off + XHCI_OP_PORTSC_BASE + (u64)XHCI_OP_PORT_STRIDE * x->max_ports, 0)) {
        printk("xhci: port registers (%u ports) extend past the BAR\n", (u32)x->max_ports);
        return -1;
    }
    if (dboff == 0 || !in_range(x, dboff, 4u * ((u64)x->max_slots + 1u))) {
        printk("xhci: doorbell array offset 0x%x is invalid for the BAR\n", dboff);
        return -1;
    }
    if (rtsoff == 0 || !in_range(x, rtsoff, XHCI_RT_IR0 + XHCI_IR_SIZE)) {
        printk("xhci: runtime registers offset 0x%x is invalid for the BAR\n", rtsoff);
        return -1;
    }

    legacy_handoff(x, hcc1);
    if (reset_controller(x) != 0)
        return -1;

    ps = xhci_rd32(x, x->op_off + XHCI_OP_PAGESIZE);
    if (!(ps & 1u)) {
        printk("xhci: controller does not support 4 KiB pages (PAGESIZE=%04x)\n", ps & 0xFFFFu);
        return -1;
    }
    if (alloc_memory(x) != 0) {
        xhci_core_teardown(x);
        x->state = XHCI_ST_FAILED;
        return -1;
    }
    cfg = xhci_rd32(x, x->op_off + XHCI_OP_CONFIG);
    xhci_wr32(x, x->op_off + XHCI_OP_CONFIG, (cfg & ~0xFFu) | x->max_slots_en);
    if ((xhci_rd32(x, x->op_off + XHCI_OP_CONFIG) & 0xFFu) != x->max_slots_en) {
        printk("xhci: CONFIG.MaxSlotsEn did not take %u\n", (u32)x->max_slots_en);
        x->state = XHCI_ST_SETUP;
        xhci_core_teardown(x);
        x->state = XHCI_ST_FAILED;
        return -1;
    }
    xhci_wr64(x, x->op_off + XHCI_OP_DCBAAP, ax_phys_to_bus(x->dcbaa_phys));
    x->state = XHCI_ST_SETUP;
    printk("xhci: version %04x, %u ports, %u slots, %u interrupters, %u-byte contexts, %s DMA, %u scratchpad pages\n",
           (u32)x->hci_version, (u32)x->max_ports, (u32)x->max_slots_en, (u32)x->max_intrs, x->ctx_size,
           x->ac64 ? "64-bit" : "32-bit", x->scratch_count);
    return 0;
}

int xhci_start(struct ax_xhci *x)
{
    u32 cmd = x->op_off + XHCI_OP_USBCMD, sts = x->op_off + XHCI_OP_USBSTS;

    xhci_wr32(x, cmd, xhci_rd32(x, cmd) | XHCI_CMD_RS);
    if (!xhci_wait32(x, sts, XHCI_STS_HCH, 0, XHCI_T_RUN_US)) {
        printk("xhci: controller did not start (HCH stays set)\n");
        return -1;
    }
    if (xhci_rd32(x, sts) & (XHCI_STS_HSE | XHCI_STS_HCE)) {
        printk("xhci: controller reports an error right after start (USBSTS=%08x)\n", xhci_rd32(x, sts));
        return -1;
    }
    x->state = XHCI_ST_RUNNING;
    return 0;
}

void xhci_shutdown(struct ax_xhci *x)
{
    if (x->state == XHCI_ST_NONE)
        return;
    xhci_ports_free(x);        /* may send commands, so the rings must still exist */
    (void)xhci_halt(x);
    xhci_rings_free(x);
    xhci_core_teardown(x);
}

int xhci_bringup(struct ax_xhci *x)
{
    int r = xhci_core_setup(x);

    if (r != 0)
        return r;
    if (xhci_rings_init(x, XHCI_RING_TRBS, XHCI_RING_TRBS) != 0) {
        xhci_core_teardown(x);
        x->state = XHCI_ST_FAILED;
        return -1;
    }
    if (xhci_start(x) != 0) {
        xhci_shutdown(x);
        x->state = XHCI_ST_FAILED;
        return -1;
    }
    r = xhci_enumerate_ports(x);
    if (r < 0) {                       /* controller unusable, or no port layer: do not report a working controller */
        xhci_shutdown(x);
        x->state = XHCI_ST_FAILED;
        return -1;
    }
    x->init_rc = r > 0 ? AX_XHCI_E_ENUM : AX_XHCI_OK;
    if (r > 0)
        printk("xhci: %d attached device(s) failed to enumerate\n", r);
    return x->init_rc;
}

static struct ax_xhci g_xhci;

int ax_xhci_init(void)
{
    struct ax_xhci *x = &g_xhci;
    int r;

    if (x->state == XHCI_ST_RUNNING)
        return x->init_rc;
    if (x->state != XHCI_ST_NONE) {
        printk("xhci: init already failed, not retrying\n");
        return -1;
    }
    memset(x, 0, sizeof *x);
    r = xhci_find(x);
    if (r == AX_XHCI_NONE)
        printk("xhci: no controller\n");
    if (r != 0) {
        if (r < 0)
            x->state = XHCI_ST_FAILED;
        return r;
    }
    r = xhci_bringup(x);
    if (r != 0 && r != AX_XHCI_E_ENUM) {
        xhci_core_teardown(x);
        x->state = XHCI_ST_FAILED;
        return r;
    }
    return r;
}
