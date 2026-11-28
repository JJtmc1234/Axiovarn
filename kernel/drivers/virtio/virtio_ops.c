/* SPDX-License-Identifier: GPL-3.0-only */
/* virtio_ops.c - the kernel's real backend for struct ax_virtio_ops (T032, L11-W03).
 * Register access is plain volatile loads and stores (BARs are mapped uncached by ax_mmio_map);
 * 8-byte accesses are two 4-byte accesses, low half first. */
#include <ax/virtio.h>
#include <ax/barrier.h>
#include <ax/delay.h>
#include <ax/dma.h>

static u64 k_mmio_read(void *ctx, const void *addr, u8 width)
{
	(void)ctx;
	switch (width) {
	case 1: return *(const volatile u8 *)addr;
	case 2: return *(const volatile u16 *)addr;
	case 4: return *(const volatile u32 *)addr;
	case 8: {
		u64 lo = *(const volatile u32 *)addr;
		u64 hi = *((const volatile u32 *)addr + 1);
		return lo | (hi << 32);
	}
	default: return ~0ull;
	}
}

static void k_mmio_write(void *ctx, void *addr, u8 width, u64 val)
{
	(void)ctx;
	switch (width) {
	case 1: *(volatile u8 *)addr = (u8)val; break;
	case 2: *(volatile u16 *)addr = (u16)val; break;
	case 4: *(volatile u32 *)addr = (u32)val; break;
	case 8:
		*(volatile u32 *)addr = (u32)val;
		*((volatile u32 *)addr + 1) = (u32)(val >> 32);
		break;
	default: break;
	}
}

static u64 k_now_us(void *ctx) { (void)ctx; return ax_clock_us(); }
static void k_delay_us(void *ctx, u32 us) { (void)ctx; ax_udelay(us); }

static void *k_dma_alloc(void *ctx, usize size, usize align, u64 *phys_out)
{
	(void)ctx;
	uint64_t p = 0;
	void *v = ax_dma_alloc_flags(size, align, AX_DMA_32BIT, &p);
	if (v && phys_out)
		*phys_out = p;
	return v;
}
static void k_dma_free(void *ctx, void *virt, usize size) { (void)ctx; ax_dma_free(virt, size); }
static u64 k_virt_to_phys(void *ctx, const void *virt) { (void)ctx; return ax_virt_to_phys(virt); }

static void k_barrier(void *ctx, int kind)
{
	(void)ctx;
	switch (kind) {
	case AX_VIRTIO_BARRIER_READ: ax_rmb(); break;
	case AX_VIRTIO_BARRIER_WRITE: ax_wmb(); break;
	default: ax_mb(); break;
	}
}

static const struct ax_virtio_ops kernel_ops = {
	.mmio_read = k_mmio_read, .mmio_write = k_mmio_write,
	.now_us = k_now_us, .delay_us = k_delay_us,
	.dma_alloc = k_dma_alloc, .dma_free = k_dma_free,
	.virt_to_phys = k_virt_to_phys, .barrier = k_barrier,
	.ctx = 0,
};

const struct ax_virtio_ops *ax_virtio_default_ops(void) { return &kernel_ops; }
