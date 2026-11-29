/* SPDX-License-Identifier: MIT */
/* AXSRC: kernel/drivers/usb/xhci_core.c */
/* AXFLAGS: -Ikernel/drivers/usb */
/* MOCK: xhci_core.c (W05) against W08's fake xHCI (fakexhci.c, modelled from the spec, not from this driver).
 * Needs tests/host/xhci/fakexhci.{c,h} (agent/L01-W08-xhci) and is built by tests/host/xhci/run.sh from there.
 * Guest memory is host memory with phys == virt, taken below 4 GiB (MAP_32BIT) so AX_DMA_32BIT is honest. */
#include "fakexhci.h"
#include "fbtest.h"
#include <ax/xhci.h>
#include <ax/dma.h>
#include "xhci_core.h"
#include <stdarg.h>
#include <string.h>
#include <sys/mman.h>

static int log_lines; static char log_last[256];
void printk(const char *f, ...) { va_list ap; va_start(ap, f); vsnprintf(log_last, sizeof log_last, f, ap); va_end(ap); log_lines++; }
static struct fakexhci *FX_CUR;
void ax_udelay(uint32_t us) { if (FX_CUR) fx_advance(FX_CUR, us); }
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
const struct ax_pci_dev *ax_pci_find_class(u32 c, u32 m, int n) { (void)c; (void)m; (void)n; return NULL; }
int ax_pci_enable(const struct ax_pci_dev *d, u16 b) { (void)d; (void)b; return 0; }
void *ax_pci_map_bar(const struct ax_pci_dev *d, int b) { (void)d; (void)b; return NULL; }
uint64_t ax_phys_to_bus(uint64_t p) { return p; }

#define ARENA (8u << 20)
static uint8_t *arena; static size_t used; static int live, bad_free, nonlow;
struct blk { void *v; size_t sz; int live; } blks[32]; static int nblk;
void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys)
{
    size_t off = (used + 4095) & ~(size_t)4095, rounded = (size + 4095) & ~(size_t)4095;
    (void)align;
    if (off + rounded > ARENA || nblk >= 32) return NULL;
    used = off + rounded; memset(arena + off, 0, size);
    blks[nblk++] = (struct blk){ arena + off, size, 1 }; live++;
    *phys = (uint64_t)(uintptr_t)(arena + off);
    if ((flags & AX_DMA_32BIT) && (*phys + size) > (1ull << 32)) nonlow++;
    return arena + off;
}
void *ax_dma_alloc(size_t s, size_t a, uint64_t *p) { return ax_dma_alloc_flags(s, a, 0, p); }
void ax_dma_free(void *v, size_t size)
{
    int i;
    for (i = 0; i < nblk; i++) if (blks[i].v == v && blks[i].live) { if (blks[i].sz != size) bad_free++; blks[i].live = 0; live--; return; }
    bad_free++;
}

static struct ax_xhci X; static struct ax_xhci_hw HW;
static int setup(const struct fx_cfg *cfg)
{
    FX_CUR = NULL; log_lines = 0; used = 0; live = 0; bad_free = 0; nonlow = 0; nblk = 0; memset(blks, 0, sizeof blks);
    FX_CUR = fx_new(cfg); fx_set_phys_map(FX_CUR, fx_phys_identity, NULL);
    HW = fx_hw(FX_CUR);
    memset(&X, 0, sizeof X); X.hw = &HW; X.mmio_len = 0x10000;
    return xhci_core_setup(&X);
}
static void clean(void)
{
    const struct fx_stats *st = fx_get_stats(FX_CUR);
    CHECK_EQ(st->bad_width, 0); CHECK_EQ(st->bad_offset, 0); CHECK_EQ(st->violations, 0);
    if (st->violations) printf("  model: %s\n", fx_violation(FX_CUR, 0));
}
static void done(void) { xhci_core_teardown(&X); fx_free(FX_CUR); FX_CUR = NULL; }

int main(void)
{
    struct fx_cfg c;
    int r;
    FBT_BEGIN("xhci_core on fakexhci");
    arena = mmap(NULL, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(arena != MAP_FAILED);

    fx_cfg_default(&c); r = setup(&c);
    CHECK_EQ(r, 0); CHECK_EQ(X.max_slots, 8); CHECK_EQ(X.max_ports, 4); CHECK_EQ(X.ctx_size, 32);
    CHECK(X.page_size == 4096 && X.state == XHCI_ST_SETUP && log_lines == 1);
    CHECK_EQ(xhci_rd32(&X, X.op_off + XHCI_OP_USBSTS) & XHCI_STS_HCH, XHCI_STS_HCH);
    CHECK_EQ(xhci_rd32(&X, X.op_off + XHCI_OP_CONFIG) & 0xFF, 8);
    CHECK_EQ(xhci_rd32(&X, X.op_off + XHCI_OP_DCBAAP), (uint32_t)X.dcbaa_phys);
    clean(); done(); CHECK(live == 0 && bad_free == 0);

    fx_cfg_default(&c); c.scratchpads = 35; r = setup(&c);
    CHECK_EQ(r, 0); CHECK_EQ(X.scratch_count, 35); CHECK(X.dcbaa[0] == X.scratch_arr_phys && live == 3);
    clean(); done(); CHECK(live == 0 && bad_free == 0);

    fx_cfg_default(&c); c.ctx64 = 1; c.ac64 = 0; r = setup(&c);
    CHECK(r == 0 && X.ctx_size == 64 && !X.ac64 && nonlow == 0); clean(); done();

    fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 5000; r = setup(&c);
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 1); clean(); done();
    fx_cfg_default(&c); c.legacy_handoff = 1; c.bios_release_us = 0xFFFFFFFFu; r = setup(&c);
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 2); CHECK(strstr(log_last, "version") != NULL); clean(); done();

    fx_cfg_default(&c); c.hcrst_us = 0xFFFFFFFFu; r = setup(&c);
    CHECK(r < 0 && log_lines == 1 && live == 0); done();
    fx_cfg_default(&c); c.cnr_us = 0xFFFFFFFFu; r = setup(&c);
    CHECK(r < 0 && log_lines == 1 && live == 0); done();
    fx_cfg_default(&c); c.pagesize = 2; r = setup(&c);
    CHECK(r < 0 && log_lines == 1 && live == 0); done();
    /* W08's stricter always-on and optional checks: pointer alignment, scratchpad array validity, 32-bit limit,
     * 64-bit write order, legacy capability not first / absent */
    fx_cfg_default(&c); c.scratchpads = 35; c.ac64 = 0; c.enforce_ac64 = 1; c.strict_order = 1; r = setup(&c);
    CHECK_EQ(r, 0); CHECK_EQ(xhci_start(&X), 0); clean(); done(); CHECK(live == 0 && bad_free == 0);
    fx_cfg_default(&c); c.scratchpads = 1023; r = setup(&c);                       /* largest scratchpad count */
    CHECK_EQ(r, 0); CHECK_EQ(xhci_start(&X), 0); clean(); done(); CHECK(live == 0 && bad_free == 0);
    fx_cfg_default(&c); c.legacy_handoff = 1; c.xecp_layout = 1; c.bios_release_us = 3000; r = setup(&c);   /* legacy cap second at 0x3010 */
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 1); clean(); done();
    fx_cfg_default(&c); c.legacy_handoff = 1; c.xecp_layout = 2; r = setup(&c);                               /* no legacy cap at all */
    CHECK_EQ(r, 0); CHECK_EQ(log_lines, 1); clean(); done();
    fx_cfg_default(&c); c.legacy_handoff = 1; c.xecp_mode = 1; r = setup(&c);
    CHECK(r == 0 && log_lines == 2); done();
    fx_cfg_default(&c); c.legacy_handoff = 1; c.xecp_mode = 2; r = setup(&c);
    CHECK(r == 0 && log_lines == 2); done();

    return FBT_END();
}
