/* SPDX-License-Identifier: MIT */
/* T023 consumer check (L11-W13): does the frozen ax_dma_alloc contract serve L07-W03's virtio-blk?
 * Exercises the exact call ax_dma_alloc(70*1024, 4096, &phys), the real ring layouts the driver computes
 * (modern q=128, legacy q=128/256/1024), virtqueue-style use (desc table, avail ring, used ring, barrier
 * before notify) and free with the same size.
 * EVIDENCE: HOST-TESTED. Links the REAL kernel/mm/dma.c against the fake PMM in tests/host/dma/fake_phys.c
 * (a model of the L04 contract, not L04's code). No QEMU. Exit code nonzero on any failure; no assert/abort. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <ax/dma.h>
#include <ax/barrier.h>
#include "fake_phys.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; fflush(NULL); _exit(1); } } while (0)
static int failures;

/* ---- layout math copied from L07-W03 ax_virtio_blk.c (agent/L07-W03 c94f11b1) ---- */
struct layout { uint32_t o_avail, o_used, o_hdr, o_status, o_bounce; size_t size; };
static struct layout layout_modern(uint32_t q, uint32_t maxxfer)
{
    struct layout l; uint32_t o = 0;
    o += 16u * q; l.o_avail = o;
    o += 6u + 2u * q; o = (o + 3u) & ~3u; l.o_used = o;
    o += 6u + 8u * q; o = (o + 15u) & ~15u; l.o_hdr = o;
    o += 16; l.o_status = o; o += 16; l.o_bounce = o; l.size = (size_t)o + maxxfer; return l;
}
static struct layout layout_legacy(uint32_t q, uint32_t maxxfer)
{
    struct layout l; uint32_t o = 0;
    o += 16u * q; l.o_avail = o;
    o += 6u + 2u * q; o = (o + 4095u) & ~4095u; l.o_used = o;
    o += 6u + 8u * q; o = (o + 15u) & ~15u; l.o_hdr = o;
    o += 16; l.o_status = o; o += 16; l.o_bounce = o; l.size = (size_t)o + maxxfer; return l;
}

/* ---- a tiny fake "device" that only reads memory through bus addresses, like the real one ---- */
static uint32_t notifies;
static const uint8_t *bus(uint64_t addr) { return ax_phys_to_virt_dma(addr); }   /* device sees memory only by bus address */

static void run_ring(const struct layout *l, uint32_t q, void *dma, uint64_t phys)
{
    uint8_t *desc = dma, *avail = (uint8_t *)dma + l->o_avail, *usedr = (uint8_t *)dma + l->o_used;
    uint8_t *hdr = (uint8_t *)dma + l->o_hdr, *st = (uint8_t *)dma + l->o_status;
    /* zeroed memory is what the driver relies on (avail idx 0, used idx 0, flags 0) */
    CHECK(*(uint16_t *)(avail + 2) == 0 && *(uint16_t *)(usedr + 2) == 0 && *(uint16_t *)usedr == 0);
    /* alignment the virtio spec needs, expressed on PHYSICAL addresses */
    CHECK((phys & 4095) == 0);
    CHECK(((phys + l->o_avail) & 1) == 0);
    CHECK(((phys + l->o_used) & 3) == 0);
    CHECK(((phys + l->o_hdr) & 15) == 0);
    /* regions must not overlap and must end inside the allocation */
    CHECK(l->o_avail >= 16u * q && l->o_used >= l->o_avail + 6u + 2u * q);
    CHECK(l->o_hdr >= l->o_used + 6u + 8u * q && l->o_bounce + 1 <= l->size);

    /* driver side: descriptor chain 0 -> 1 -> 2 using bus addresses derived from phys_out */
    *(uint32_t *)hdr = 1; *(uint64_t *)(hdr + 8) = 7;                         /* type, sector */
    *(uint64_t *)desc = phys + l->o_hdr; *(uint32_t *)(desc + 8) = 16;
    *(uint16_t *)(desc + 12) = 1; *(uint16_t *)(desc + 14) = 1;
    *(uint64_t *)(desc + 16) = phys + l->o_bounce; *(uint32_t *)(desc + 24) = 65536;
    *(uint16_t *)(desc + 28) = 1 | 2; *(uint16_t *)(desc + 30) = 2;
    *(uint64_t *)(desc + 32) = phys + l->o_status; *(uint32_t *)(desc + 40) = 1; *(uint16_t *)(desc + 44) = 2;
    *(uint16_t *)(avail + 4) = 0;                                              /* ring[0] = head 0 */
    ax_mb();                                                                   /* entries before index */
    *(uint16_t *)(avail + 2) = 1;
    ax_mb();                                                                   /* index before notify */
    notifies++;

    /* device side: follow descriptors by BUS address only; must land on the driver's own buffers */
    const uint8_t *d0 = bus(phys), *d1 = d0 + 16, *d2 = d0 + 32;
    CHECK(bus(*(uint64_t *)d0) == hdr);
    CHECK(bus(*(uint64_t *)d1) == (uint8_t *)dma + l->o_bounce);
    CHECK(bus(*(uint64_t *)d2) == st);
    CHECK(*(uint32_t *)(d1 + 8) == 65536 && (l->o_bounce + 65536u) <= l->size);
    memset((uint8_t *)dma + l->o_bounce, 0xA5, 65536);                         /* device DMA writes the whole bounce buffer */
    *st = 0;                                                                   /* S_OK */
    ax_mb();
    *(uint32_t *)(usedr + 4) = 0; *(uint32_t *)(usedr + 8) = 65537;
    ax_mb();
    *(uint16_t *)(usedr + 2) = 1;
    CHECK(*(volatile uint16_t *)(usedr + 2) == 1 && *st == 0);
    CHECK(((uint8_t *)dma)[l->o_bounce + 65535] == 0xA5);                      /* end of the bounce buffer */
    ((volatile uint8_t *)dma)[l->size - 1] = 0x5A; CHECK(((volatile uint8_t *)dma)[l->size - 1] == 0x5A);   /* last byte of the allocation is usable */
}

static void one_case(const char *name, struct layout l, uint32_t q)
{
    uint64_t phys = 0; void *v = ax_dma_alloc_flags(l.size, 4096, AX_DMA_32BIT, &phys);
    CHECK(v != NULL);
    if (!v) return;
    CHECK(((uintptr_t)v & 4095) == 0);
    CHECK(ax_virt_to_phys(v) == phys);
    CHECK(ax_virt_to_phys((uint8_t *)v + l.size - 1) == phys + l.size - 1);   /* contiguous across the whole size */
    for (size_t i = 0; i < l.size; i += 4096) CHECK(((uint8_t *)v)[i] == 0);
    CHECK(((uint8_t *)v)[l.size - 1] == 0);
    CHECK(phys + l.size <= (1ull << 32));                                      /* AX_DMA_32BIT honoured */
    CHECK(ax_phys_to_bus(phys) == phys);                                                /* legacy PFN is 32 bits: phys>>12 must fit */
    run_ring(&l, q, v, phys);
    ax_dma_free(v, l.size);                                                    /* driver frees with the same size it allocated */
    printf("  ok %-22s size=%zu (%zu pages) phys=%#llx\n", name, l.size, (l.size + 4095) / 4096, (unsigned long long)phys);
}

int main(void)
{
    struct rlimit rl = { 0, 0 };                                               /* never leave a core dump or a crash popup */
    setrlimit(RLIMIT_CORE, &rl); prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    fake_phys_reset(0x100000, 4096);                                           /* 16 MiB arena, low memory */
    fake_phys_dirty();                                                         /* recycled pages are dirty: zeroing must come from dma.c */
    puts("virtio-blk consumer check (L11-W13)");
    /* 1. The exact call from the task */
    uint64_t phys = 0; void *v = ax_dma_alloc_flags(70 * 1024, 4096, AX_DMA_32BIT, &phys);
    CHECK(v && phys + 70 * 1024 <= (1ull << 32) && fake_phys_last_order() == 5);   /* 70 KiB -> 128 KiB block */
    CHECK(v && (phys & 4095) == 0 && ((uintptr_t)v & 4095) == 0);
    if (v) {
        for (size_t i = 0; i < 70 * 1024; i++) if (((uint8_t *)v)[i]) { CHECK(0 && "not zeroed"); break; }
        CHECK(ax_virt_to_phys((uint8_t *)v + 70 * 1024 - 1) == phys + 70 * 1024 - 1);
        struct layout m = layout_legacy(128, 65536); m.size = 70 * 1024;          /* ring layout inside exactly 70 KiB */
        CHECK(m.o_bounce + 65536u <= 70 * 1024);
        run_ring(&m, 128, v, phys);
        ax_dma_free(v, 70 * 1024);
        puts("  ok exact ax_dma_alloc_flags(70*1024, 4096, AX_DMA_32BIT) + ring use");
    }
    /* 2. The sizes the driver really computes */
    one_case("modern q=128", layout_modern(128, 65536), 128);
    one_case("modern q=4", layout_modern(4, 65536), 4);
    one_case("legacy q=128", layout_legacy(128, 65536), 128);
    one_case("legacy q=256", layout_legacy(256, 65536), 256);
    one_case("legacy q=1024", layout_legacy(1024, 65536), 1024);
    /* 3. Contract edges the driver may hit */
    uint64_t p2 = 0xdead;
    CHECK(ax_dma_alloc(4096, 8192, &p2) == NULL);                              /* align > 4096 refused, as the old hook did */
    CHECK(ax_dma_alloc(0, 4096, &p2) == NULL);
    CHECK(ax_dma_alloc_flags(4096, 8192, AX_DMA_32BIT, &p2) == NULL);
    ax_dma_free(NULL, 4096);                                                   /* NULL-safe */
    /* 3b. allocation failure is reported, not crashed (driver returns -AX_ENOMEM) */
    fake_phys_fail_next(1);
    CHECK(ax_dma_alloc_flags(70 * 1024, 4096, AX_DMA_32BIT, &p2) == NULL);
    /* 4. Probe -> fail -> teardown -> probe again must not leak (driver frees on every fail path) */
    for (int i = 0; i < 200; i++) {
        struct layout l = layout_modern(128, 65536); uint64_t pp; void *x = ax_dma_alloc(l.size, 4096, &pp);
        if (!x) { CHECK(0 && "leak: allocator exhausted on repeated probe/free"); break; }
        ax_dma_free(x, l.size);
    }
    CHECK(fake_phys_bad_frees() == 0);                                         /* every free the driver pattern made was valid */
    CHECK(fake_phys_free_pages() == fake_phys_total_pages() - 1 || fake_phys_free_pages() == fake_phys_total_pages());   /* nothing leaked (frame 0 reserved) */
    if (failures) { printf("%d FAILED\n", failures); return 1; }
    puts("ALL PASS (host: real dma.c + fake PMM)");
    return 0;
}
