/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/virtio.h - shared virtio 1.x (modern, PCI transport) layer and split virtqueue (T032).
 *
 * API v0.2 by L11-W01 from agents/L11/T032-API-DECISIONS.md (3ac81594) plus L07-W03's additions.
 * Frozen after L07 confirms; change only via lead L11. Design and usage: docs/VIRTIO.md. Implementations (not in this header):
 *   kernel/drivers/virtio/virtio_pci.c, virtqueue.c (L11 workers).
 *
 * Compiles freestanding and on the host: only ax/types.h and ax/pci.h are included. Return values
 * are 0 or a negative errno value (-EINVAL, -ENODEV, -ENOSPC, -EIO, -ETIMEDOUT, -ENOTSUP, -ENOMEM,
 * -EPROTO, -EAGAIN, -EBUSY; numerically the AX_E* values of ax/syscall.h) unless stated.
 *
 * v1 limits: polling only (no interrupts), single CPU, not callable from IRQ context, indirect
 * descriptors and packed rings are not supported. MODERN ONLY: no legacy or transitional I/O path.
 * Ring memory comes from ax_dma_alloc_flags(..., AX_DMA_32BIT, ...) (ax/dma.h).
 */
#ifndef AX_VIRTIO_H
#define AX_VIRTIO_H

#include <ax/types.h>
#include <ax/pci.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Little-endian helpers ------------------------------------------------------------------
 * Virtio 1.x ring and config fields are little endian. leNN are wire-format types: only read or
 * write them through the helpers below, so a big-endian host build stays correct. */
typedef u16 ax_le16;
typedef u32 ax_le32;
typedef u64 ax_le64;

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define AX_VIRTIO_BSWAP16(x) ((u16)__builtin_bswap16(x))
#define AX_VIRTIO_BSWAP32(x) ((u32)__builtin_bswap32(x))
#define AX_VIRTIO_BSWAP64(x) ((u64)__builtin_bswap64(x))
#else
#define AX_VIRTIO_BSWAP16(x) ((u16)(x))
#define AX_VIRTIO_BSWAP32(x) ((u32)(x))
#define AX_VIRTIO_BSWAP64(x) ((u64)(x))
#endif

static inline ax_le16 ax_cpu_to_le16(u16 v) { return AX_VIRTIO_BSWAP16(v); }
static inline ax_le32 ax_cpu_to_le32(u32 v) { return AX_VIRTIO_BSWAP32(v); }
static inline ax_le64 ax_cpu_to_le64(u64 v) { return AX_VIRTIO_BSWAP64(v); }
static inline u16 ax_le16_to_cpu(ax_le16 v) { return AX_VIRTIO_BSWAP16(v); }
static inline u32 ax_le32_to_cpu(ax_le32 v) { return AX_VIRTIO_BSWAP32(v); }
static inline u64 ax_le64_to_cpu(ax_le64 v) { return AX_VIRTIO_BSWAP64(v); }

/* ---- Constants ------------------------------------------------------------------------------ */

/* PCI identity (virtio 1.x). Modern device id = 0x1040 + virtio device type. */
#define AX_VIRTIO_PCI_VENDOR       0x1AF4u
#define AX_VIRTIO_PCI_MODERN_BASE  0x1040u
#define AX_VIRTIO_ID_NET           1u
#define AX_VIRTIO_ID_BLOCK         2u

/* Device status bits (common cfg device_status). 0 = reset. */
#define AX_VIRTIO_STATUS_ACKNOWLEDGE        1u
#define AX_VIRTIO_STATUS_DRIVER             2u
#define AX_VIRTIO_STATUS_DRIVER_OK          4u
#define AX_VIRTIO_STATUS_FEATURES_OK        8u
#define AX_VIRTIO_STATUS_DEVICE_NEEDS_RESET 64u
#define AX_VIRTIO_STATUS_FAILED             128u

/* Feature bits, as bit numbers (use AX_VIRTIO_BIT(n) for the mask). */
#define AX_VIRTIO_BIT(n)                   (1ull << (n))
#define AX_VIRTIO_F_NOTIFY_ON_EMPTY        24   /* ring transport bits */
#define AX_VIRTIO_F_ANY_LAYOUT             27
#define AX_VIRTIO_F_RING_INDIRECT_DESC     28   /* never negotiated in v1 */
#define AX_VIRTIO_F_RING_EVENT_IDX         29   /* never negotiated in v1 */
#define AX_VIRTIO_F_VERSION_1              32   /* mandatory: the layer is modern-only */
#define AX_VIRTIO_F_ACCESS_PLATFORM        33
#define AX_VIRTIO_F_RING_PACKED            34   /* never negotiated in v1 */
/* Feature bits 24..40 are transport features; device-type bits (net, blk) live below 24 and are
 * defined by the drivers. */

/* PCI capability cfg_type values (struct ax_pci_virtio_cap.cfg_type). */
#define AX_VIRTIO_PCI_CAP_COMMON_CFG  1u
#define AX_VIRTIO_PCI_CAP_NOTIFY_CFG  2u
#define AX_VIRTIO_PCI_CAP_ISR_CFG     3u
#define AX_VIRTIO_PCI_CAP_DEVICE_CFG  4u
#define AX_VIRTIO_PCI_CAP_PCI_CFG     5u

/* Common configuration structure offsets (virtio 1.x section 4.1.4.3, little endian). */
#define AX_VIRTIO_COMMON_DFSELECT      0x00u  /* le32 device_feature_select */
#define AX_VIRTIO_COMMON_DF            0x04u  /* le32 device_feature */
#define AX_VIRTIO_COMMON_GFSELECT      0x08u  /* le32 driver_feature_select */
#define AX_VIRTIO_COMMON_GF            0x0Cu  /* le32 driver_feature */
#define AX_VIRTIO_COMMON_MSIX          0x10u  /* le16 config_msix_vector */
#define AX_VIRTIO_COMMON_NUMQ          0x12u  /* le16 num_queues */
#define AX_VIRTIO_COMMON_STATUS        0x14u  /* u8   device_status */
#define AX_VIRTIO_COMMON_CFGGEN        0x15u  /* u8   config_generation */
#define AX_VIRTIO_COMMON_Q_SELECT      0x16u  /* le16 queue_select */
#define AX_VIRTIO_COMMON_Q_SIZE        0x18u  /* le16 queue_size */
#define AX_VIRTIO_COMMON_Q_MSIX        0x1Au  /* le16 queue_msix_vector */
#define AX_VIRTIO_COMMON_Q_ENABLE      0x1Cu  /* le16 queue_enable */
#define AX_VIRTIO_COMMON_Q_NOTIFY_OFF  0x1Eu  /* le16 queue_notify_off */
#define AX_VIRTIO_COMMON_Q_DESC        0x20u  /* le64 queue_desc */
#define AX_VIRTIO_COMMON_Q_AVAIL       0x28u  /* le64 queue_driver */
#define AX_VIRTIO_COMMON_Q_USED        0x30u  /* le64 queue_device */
#define AX_VIRTIO_COMMON_LEN           0x38u
#define AX_VIRTIO_MSI_NO_VECTOR        0xFFFFu

/* ---- Split virtqueue ring structures (virtio 1.x section 2.7), little endian ---------------- */
#define AX_VRING_DESC_F_NEXT      1u
#define AX_VRING_DESC_F_WRITE     2u   /* device writes this buffer */
#define AX_VRING_DESC_F_INDIRECT  4u   /* not used in v1 */
#define AX_VRING_AVAIL_F_NO_INTERRUPT 1u
#define AX_VRING_USED_F_NO_NOTIFY     1u

#define AX_VRING_MAX_QUEUE_SIZE 32768u /* spec maximum; power of two */

struct ax_vring_desc {          /* 16 bytes, 16-byte aligned */
    ax_le64 addr;               /* bus address (== physical on x86-64, see ax_phys_to_bus) */
    ax_le32 len;
    ax_le16 flags;
    ax_le16 next;
};

struct ax_vring_avail {         /* 2-byte aligned */
    ax_le16 flags;
    ax_le16 idx;
    ax_le16 ring[];             /* queue_size entries, then (unused in v1) used_event */
};

struct ax_vring_used_elem {
    ax_le32 id;                 /* head descriptor index */
    ax_le32 len;                /* bytes written by the device */
};

struct ax_vring_used {          /* 4-byte aligned */
    ax_le16 flags;
    ax_le16 idx;
    struct ax_vring_used_elem ring[];  /* queue_size entries, then (unused) avail_event */
};

/* Byte layout of one ring block for a queue of n entries (n a power of two, 1..32768): descriptor
 * table, then avail ring, then used ring, each at its required alignment. The block is allocated
 * as one physically contiguous AX_DMA_32BIT allocation, so the total must stay within 4 MiB. */
#define AX_VRING_ALIGN_UP(x, a)  (((x) + (a) - 1u) & ~((a) - 1u))
#define AX_VRING_DESC_OFF(n)     0u
#define AX_VRING_AVAIL_OFF(n)    ((u32)(16u * (n)))
#define AX_VRING_USED_OFF(n)     AX_VRING_ALIGN_UP(AX_VRING_AVAIL_OFF(n) + 6u + 2u * (n), 4u)
#define AX_VRING_BYTES(n)        (AX_VRING_USED_OFF(n) + 6u + 8u * (n))

/* ---- Backend injection (host tests, mocks) --------------------------------------------------
 * Time, registers, DMA and barriers go through this table, so a host test (L07's blk mock, a fake
 * device implementing the device side of the ring, a fake clock) can plug in under the real
 * transport code. ops NULL in probe/attach selects ax_virtio_default_ops(): real MMIO, ax_clock_us,
 * ax_poll_until_us/ax_delay_us, ax_dma_alloc_flags(AX_DMA_32BIT), ax/barrier.h. The table must
 * outlive the device.
 *
 * mmio_*: addr is inside a region given to attach; width 1, 2, 4 or 8; values are in CPU byte
 * order (the layer does the little-endian conversion on the ring, the ops do plain register access).
 * An 8-byte access may be done as two 4-byte accesses, low half first. */
enum { AX_VIRTIO_BARRIER_FULL = 0, AX_VIRTIO_BARRIER_READ = 1, AX_VIRTIO_BARRIER_WRITE = 2 };

struct ax_virtio_ops {
    u64  (*mmio_read)(void *ctx, const void *addr, u8 width);
    void (*mmio_write)(void *ctx, void *addr, u8 width, u64 val);
    u64  (*now_us)(void *ctx);                 /* monotonic; fake clock in tests */
    void (*delay_us)(void *ctx, u32 us);
    void *(*dma_alloc)(void *ctx, usize size, usize align, u64 *phys_out); /* zeroed, contiguous, < 4 GiB */
    void (*dma_free)(void *ctx, void *virt, usize size);
    u64  (*virt_to_phys)(void *ctx, const void *virt);                      /* 0 = unmapped */
    void (*barrier)(void *ctx, int kind);      /* AX_VIRTIO_BARRIER_* ; ax_mb/ax_rmb/ax_wmb */
    void *ctx;
};

/* Real-hardware backend. Never NULL. */
const struct ax_virtio_ops *ax_virtio_default_ops(void);

/* ---- Device ---------------------------------------------------------------------------------- */
#define AX_VIRTIO_MAX_QUEUES 8u    /* v1: queue index >= 8 -> -EINVAL */
#define AX_VIRTIO_DEFAULT_RESET_TIMEOUT_US 1000000u  /* 1 s */
#define AX_VQ_MAX_CHAIN 16u        /* ax_vq_add: 1 <= n <= 16 */
#define AX_VQ_MAX_SIZE  4096u      /* the layer caps every queue at 4096 entries */

struct ax_virtqueue;               /* opaque, defined in virtqueue.c */

/* The pointers in this struct are OPAQUE COOKIES for the layer: it NEVER dereferences them. Every
 * register access goes through ops->mmio_read/mmio_write (only ring memory from ops->dma_alloc is
 * touched directly), so a mock may encode pointer -> offset. Accesses are never wider than the
 * requested width, except 8-byte common-cfg writes (queue_desc/driver/device), which may be two
 * 4-byte accesses, low half first. ax_virtio_cfg_read of width 8 is two 4-byte reads, LOW THEN
 * HIGH, inside the generation retry.
 *
 * PRIVATE: registers of one device, already mapped (filled by ax_virtio_probe from the PCI
 * capabilities, or by the internal attach in tests). Drivers must not touch them. Defined here only
 * so ax_virtio_dev has a complete layout. */
struct ax_virtio_regions {
    void *common;          /* AX_VIRTIO_COMMON_* offsets, >= AX_VIRTIO_COMMON_LEN bytes */
    void *notify;
    u32   notify_len;
    u32   notify_mult;     /* notify_off_multiplier */
    void *isr;             /* may be NULL (polling only) */
    void *devcfg;          /* device-specific config, may be NULL */
    u32   devcfg_len;
};

/* Caller provides the storage. Public fields are read-only for drivers except reset_timeout_us. */
struct ax_virtio_dev {
    u16 device_type;                 /* virtio device type (1 net, 2 block, ...) */
    u16 num_queues;                  /* reported by the device */
    u64 features_offered;
    u64 features_negotiated;         /* 0 before negotiate */
    u32 reset_timeout_us;            /* reset/status wait bound, default 1 s; tests may lower it */
    /* private to the layer */
    const struct ax_virtio_ops *ops;
    struct ax_virtio_regions regs;
    u64 feature_mask;                /* bits a driver allows (default: all) */
    u8  status;                      /* shadow of device_status */
    bool rings_leaked;               /* set when a reset was not confirmed (see ax_virtio_reset) */
    struct ax_virtqueue *queues[AX_VIRTIO_MAX_QUEUES];
};

/* Current device_status register (read through ops), so a driver can notice
 * AX_VIRTIO_STATUS_DEVICE_NEEDS_RESET (64) or FAILED after a timeout or odd completion. */
u8   ax_virtio_status(const struct ax_virtio_dev *d);

/* Time through the ops table, for drivers (their own request timeouts, e.g. blk 2 s). */
u64  ax_virtio_now_us(const struct ax_virtio_dev *d);
void ax_virtio_delay_us(const struct ax_virtio_dev *d, u32 us);

/* ---- Transport -------------------------------------------------------------------------------
 * Order: probe/attach -> (set_feature_mask) -> negotiate -> queue_setup per queue -> start -> I/O.
 * On any error after probe call ax_virtio_fail(). Teardown: ax_virtio_reset, then ax_virtio_free. */

/* Find the common/notify/isr/device capabilities (ax_pci_virtio_cap), map BARs (ax_pci_map_bar),
 * enable memory space and bus master (ax_pci_enable), reset the device, set ACKNOWLEDGE | DRIVER.
 * A capability for which ax_pci_virtio_cap fails (e.g. bar > 5, short notify cap) is SKIPPED, the
 * walk continues (ax_pci_next_vendor_cap from that offset), and among several caps of one cfg_type
 * the first VALID one wins; an invalid cap listed first never hides a valid later one. If a
 * required cfg_type (common, notify) has only invalid caps the result is -ENODEV. A failed probe
 * leaves nothing to free (it undoes any partial setup).
 * Returns -ENODEV if pci is not a virtio function, OR if it has no modern capabilities
 * (transitional-only devices are not supported and are never driven through the legacy I/O path),
 * -EINVAL on a malformed capability, -ETIMEDOUT if the reset is not confirmed. */
int  ax_virtio_probe(const struct ax_pci_dev *pci, const struct ax_virtio_ops *ops,
                     struct ax_virtio_dev *out);
/* Host tests and non-PCI buses attach through the internal kernel/drivers/virtio/virtio_pci.h
 * (ax_virtio_attach), which is not part of this public API. */

/* Features. offered/negotiated are u64 (VIRTIO_F_VERSION_1 is bit 32).
 * set_feature_mask: bits the driver allows, so it can drop bits it does not implement (applies to
 *   the offered set; AX_VIRTIO_F_VERSION_1 cannot be dropped).
 * negotiate: final = offered & (want | required | VERSION_1) & mask (bits in `required` are
 *   implicitly part of want). VERSION_1 is added by the layer. Every
 *   bit in `required` must be in final, else -ENOTSUP (the layer calls ax_virtio_fail). If the
 *   device clears FEATURES_OK on read-back the result is -ENODEV and the device is left FAILED
 *   then reset. On success *negotiated (may be NULL) and dev->features_negotiated are set. */
u64  ax_virtio_features(const struct ax_virtio_dev *d);              /* offered */
u64  ax_virtio_features_negotiated(const struct ax_virtio_dev *d);   /* 0 before negotiate */
void ax_virtio_set_feature_mask(struct ax_virtio_dev *d, u64 allowed);
int  ax_virtio_negotiate(struct ax_virtio_dev *d, u64 want, u64 required, u64 *negotiated);

/* Queues. After negotiate, before start. max_size 0 = no caller cap; the layer caps at 4096;
 * size = min(device queue size, max_size) rounded down to a power of two. A device queue size of
 * 0 means the queue is unavailable and the call returns -ENODEV. One AX_DMA_32BIT ring
 * allocation per queue. */
int  ax_virtio_queue_setup(struct ax_virtio_dev *d, u16 index, u16 max_size,
                           struct ax_virtqueue **out);
/* Address of the notify register of a set-up queue (notify base + queue_notify_off * notify_mult),
 * NULL otherwise. Writing the queue index (16 bit) there kicks the queue. */
void *ax_virtio_queue_notify_addr(const struct ax_virtio_dev *d, u16 index);

/* Set DRIVER_OK. 0, or -EIO if the device shows NEEDS_RESET or FAILED. */
int  ax_virtio_start(struct ax_virtio_dev *d);

/* fail: set FAILED (0x80), then ax_virtio_reset; returns reset's result.
 * reset: write 0 to device_status and wait up to dev->reset_timeout_us for read-back 0.
 *   0 = confirmed: all queues are then DEAD. In-flight cookies are dropped and never returned; the
 *   vq pointers must not be used again, and are invalid after ax_virtio_free. Set up queues again
 *   with ax_virtio_queue_setup after free (or probe).
 *   -ETIMEDOUT otherwise: then every queue is POISONED (ax_vq_add -> -EIO,
 *   ax_vq_poisoned() true) and NOTHING is freed (the device may still DMA).
 * free: release the ring memory of every queue, i.e. the internal ax_vq_destroy(vq, device_quiesced)
 *   frees the rings iff the device is quiesced (confirmed reset, or the queue was never enabled),
 *   regardless of poison. Only after a confirmed reset: then it returns 0 and
 *   is idempotent (a second call returns 0, nothing to free). After an unconfirmed reset it leaks
 *   the rings on purpose and returns -EBUSY. After a free (0) the struct may be reused with
 *   probe/attach. All three are NULL-safe (-EINVAL for NULL). */
int  ax_virtio_fail(struct ax_virtio_dev *d);
int  ax_virtio_reset(struct ax_virtio_dev *d);
int  ax_virtio_free(struct ax_virtio_dev *d);

/* Device-specific config. cfg_read: width 1, 2, 4 or 8; bounds-checked against ax_virtio_cfg_len
 * (-EINVAL beyond it or without a device cfg area); the generation counter is re-checked and
 * the read retried up to 8 times (-EIO if it never settles). 8-byte values are read as two
 * 32-bit halves, low first (safe for blk capacity, seg_max, blk_size). *out untouched on error.
 * cfg_write: same checks, no retry. */
int  ax_virtio_cfg_read(const struct ax_virtio_dev *d, u32 off, u8 width, u64 *out);
int  ax_virtio_cfg_write(const struct ax_virtio_dev *d, u32 off, u8 width, u64 val);
u32  ax_virtio_cfg_len(const struct ax_virtio_dev *d);

/* ---- Virtqueue -------------------------------------------------------------------------------
 * Queue depth > 1: many requests may be in flight until descriptors run out. Indirect descriptors
 * are not used. Not thread-safe, not callable from IRQ context (v1). Phys addresses passed in are
 * BUS addresses (== physical on this kernel, see ax_phys_to_bus); the layer never touches caller
 * buffers, and the ring memory is owned by the layer. */

struct ax_vq_buf {
    u64  phys;             /* bus address */
    u32  len;              /* > 0 */
    bool device_writes;    /* device writes into this buffer; directions may be mixed in one chain */
};

/* Queue a chain of n buffers (1 <= n <= AX_VQ_MAX_CHAIN and n <= queue size) and publish it in
 * the avail ring. cookie is returned by ax_vq_get. Does not notify: call ax_vq_kick (several adds
 * per kick are fine). Returns 0, -ENOSPC (fewer than n free descriptors; nothing queued),
 * -EIO (queue poisoned), -EINVAL (bufs NULL, n == 0 or n > 16, buf.len == 0, buf.phys == 0, NULL
 * cookie; nothing queued). n > free descriptors, including n > queue size, is -ENOSPC and never
 * corrupts the ring. A chain with every buffer device-readable (e.g. net tx) is accepted. */
int  ax_vq_add(struct ax_virtqueue *vq, const struct ax_vq_buf *bufs, unsigned n, void *cookie);

/* Barrier inside, then the notify store, unless the device set USED_F_NO_NOTIFY. */
void ax_vq_kick(struct ax_virtqueue *vq);

/* Pop one completion. 0: *cookie (and *len, may be NULL) set, descriptors freed. -EAGAIN: none
 * used. -EPROTO: the device returned an id that is not in flight, or len larger than the
 * writable bytes of the chain; nothing is consumed and the queue becomes poisoned. Once
 * ax_vq_poisoned() is true, ax_vq_get is safe to call and returns -EPROTO or -EIO, never a
 * stale cookie, and leaves *cookie untouched. */
int  ax_vq_get(struct ax_virtqueue *vq, void **cookie, u32 *len);
bool ax_vq_poisoned(const struct ax_virtqueue *vq);

unsigned ax_vq_free_descs(const struct ax_virtqueue *vq);
u16      ax_vq_size(const struct ax_virtqueue *vq);   /* 1..4096; a device may offer 1 or 2 */
unsigned ax_vq_index(const struct ax_virtqueue *vq);

/* Reserved for an interrupt-driven version; v1 returns -ENOTSUP and never calls cb. */
int  ax_vq_set_callback(struct ax_virtqueue *vq, void (*cb)(struct ax_virtqueue *, void *), void *arg);

#ifdef __cplusplus
}
#endif

#endif /* AX_VIRTIO_H */
