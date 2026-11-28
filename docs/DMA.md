<!-- SPDX-License-Identifier: MIT -->
# DMA allocator, address translation, barriers, delay (T023)

Headers: `kernel/include/ax/dma.h`, `barrier.h`, `delay.h` (frozen API, changes only via lead L11).
Status: API headers only. The implementation lives in `kernel/mm/dma.c`, `kernel/mm/addr.c`,
`kernel/arch/x86_64/tsc.c` and `kernel/core/delay.c` (other L11 workers). Nothing here has been
run in QEMU yet; this document makes no runtime claims.

## Contract
- `ax_dma_alloc(size, align, &phys)`: zeroed, physically contiguous, `NULL` on failure. `size > 0`,
  `align` a power of two up to 4096 (0 means 1), otherwise `NULL`.
- `ax_dma_alloc_flags(..., AX_DMA_32BIT, ...)`: guarantees `phys + size <= 4 GiB`.
- `ax_dma_free(virt, size)`: `size` must equal the allocation size. `NULL` is a no-op. Bad or
  double frees are rejected and counted, not acted on.
- `ax_virt_to_phys(virt)`: 0 means unmapped. This is unambiguous because the PMM never hands out frame 0. `ax_phys_to_virt_dma(phys)` aliases `ax_phys_to_virt`.
- `ax_phys_to_bus(phys)`: identity on x86-64 without an IOMMU. Always call it for device-visible addresses.

## Limits (v1)
- Backed by `ax_page_alloc(order)`, `order = ceil(log2(pages))`; the whole 2^order block is held and
  freed together. Waste is up to nearly 50% (a 70 KiB request takes 128 KiB).
- Alignment above one page (4096) is not supported.
- Without `AX_DMA_32BIT` the PMM may return memory above 4 GiB. A driver whose device cannot address
  it (legacy virtio queues use a 32-bit PFN) must call `ax_dma_alloc_flags(..., AX_DMA_32BIT, ...)`.
- The tracking table holds 64 live allocations. A full table and PMM exhaustion both make the alloc fail (`NULL`).
- A free with a mismatched size leaves the block live (a leak by design); the `bad_frees` counter is the signal.
- Largest single request: 4 MiB.
- Not callable from IRQ context and single CPU only (v1, same as the PMM). Call from process or init
  context only, and never from two CPUs at once.
- Size and align limits: `size > 0`, `align` a power of two <= 4096 (0 means 1); anything else returns `NULL`.
- Order rounding: the request is rounded up to 2^order pages and the whole block is zeroed, so a
  70 KiB request holds a 128 KiB block and pays the cost of zeroing 128 KiB.
- Depends on the L04 page allocator and mapper (T005), which are not on main at the time of writing.

## Barriers
`ax_barrier()` is a compiler barrier only. `ax_mb()`/`ax_rmb()`/`ax_wmb()` emit mfence/lfence/sfence on
x86 and `__sync_synchronize()` elsewhere (host tests). On x86 write-back memory stores and loads are
not reordered among themselves, but a store may pass a later load, so use `ax_mb()` between writing a
descriptor and reading a status the device updates, and `ax_wmb()` before the doorbell if any
write-combining or non-temporal stores were used.

## Delay
`ax_clock_us()` is monotonic microseconds (TSC calibrated against PIT channel 2). `ax_udelay` and
`ax_mdelay` busy-wait. `ax_poll_until_us(cond, arg, timeout_us)` polls and returns true if `cond` held
before the timeout.

`ax_clock_us()` returns 0 until `ax_clock_init()` has run (it wraps `ax_refclk_ns`), so before that
`ax_poll_until_us` falls back to counting `ax_delay_us` steps. `ax_udelay`/`ax_mdelay` work at any boot
stage via `ax_delay_us` from `ax/time.h`.

## Example: virtio-blk queue memory (~70 KiB, 4096-aligned)
```c
#include <ax/dma.h>
#include <ax/barrier.h>
#include <ax/delay.h>

#define VQ_BYTES (70 * 1024)

static bool used_ready(void *arg) { return *(volatile uint16_t *)arg != 0; }

int vblk_setup_queue(void)
{
    uint64_t phys;
    /* legacy virtio queues use a 32-bit PFN, so the memory must be below 4 GiB */
    void *vq = ax_dma_alloc_flags(VQ_BYTES, 4096, AX_DMA_32BIT, &phys);   /* zeroed, contiguous */
    if (!vq)
        return -1;
    uint64_t bus = ax_phys_to_bus(phys);              /* program this into the device */
    /* ... write descriptors into vq, then: */
    ax_wmb();                                         /* descriptors visible before doorbell */
    /* notify device with `bus` / queue index here */
    if (!ax_poll_until_us(used_ready, /* &used->idx */ vq, 100 * 1000)) {
        ax_dma_free(vq, VQ_BYTES);                    /* size must match */
        return -2;
    }
    ax_rmb();                                         /* read used ring after seeing idx */
    (void)bus;
    return 0;
}
```
The example is illustrative and has not been compiled against a device or run in QEMU.
