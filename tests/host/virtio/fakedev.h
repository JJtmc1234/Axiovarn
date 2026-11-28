/* SPDX-License-Identifier: MIT */
/* MOCK: device side of a modern (1.x) virtio-pci function for host tests. NOT hardware.
 * Owner: L11-W05 (T032). Models the common cfg block (virtio 1.x spec 4.1.4.3), the notify
 * region, ISR and device-specific cfg as plain memory behind fd_read()/fd_write(). It does not
 * depend on ax/virtio.h; the test glue maps ax_virtio_ops mmio_read/write onto these.
 * Fault knobs are plain fields, set them before the driver runs. Host only. */
#ifndef AX_TESTS_VIRTIO_FAKEDEV_H
#define AX_TESTS_VIRTIO_FAKEDEV_H

#include <stdint.h>

/* region ids, matching the four virtio vendor cap cfg_type values 1..4 */
#define FD_REG_COMMON 1
#define FD_REG_NOTIFY 2
#define FD_REG_ISR    3
#define FD_REG_DEVICE 4

/* common cfg offsets */
#define FD_DFSEL   0x00
#define FD_DF      0x04
#define FD_GFSEL   0x08
#define FD_GF      0x0c
#define FD_MSIX    0x10
#define FD_NUMQ    0x12
#define FD_STATUS  0x14
#define FD_CFGGEN  0x15
#define FD_QSEL    0x16
#define FD_QSIZE   0x18
#define FD_QMSIX   0x1a
#define FD_QENABLE 0x1c
#define FD_QNOFF   0x1e
#define FD_QDESC   0x20
#define FD_QDRIVER 0x28
#define FD_QDEVICE 0x30
#define FD_COMMON_LEN 0x38

/* status bits */
#define FD_ST_ACK      0x01
#define FD_ST_DRIVER   0x02
#define FD_ST_DRIVEROK 0x04
#define FD_ST_FEATOK   0x08
#define FD_ST_NEEDS_RESET 0x40
#define FD_ST_FAILED   0x80

#define FD_MAXQ 8
#define FD_MAX_STATUS_LOG 64
#define FD_DEVCFG_LEN 64

#define FD_VIRTIO_F_VERSION_1 (1ull << 32)

struct fd_queue {
	uint16_t size;          /* max size the device offers; 0 = queue unavailable */
	uint16_t notify_off;
	uint16_t enable;
	unsigned enable_seq;    /* d->seq when queue_enable was last written 1 */
	uint64_t desc, driver, device;
};

struct fakedev {
	uint64_t offered;       /* device feature bits */
	uint64_t driver_feat;   /* what the driver wrote */
	uint32_t dfsel, gfsel;
	uint8_t status;
	uint8_t cfg_gen;
	uint16_t qsel, numq;
	struct fd_queue q[FD_MAXQ];
	uint8_t devcfg[FD_DEVCFG_LEN];
	uint8_t isr;
	uint8_t notify_log_n;   /* writes seen in the notify region */
	struct { uint32_t off; uint32_t val; } notify_log[16];

	/* status-write history, in order: every value the driver wrote to device_status */
	uint8_t status_log[FD_MAX_STATUS_LOG];
	unsigned status_log_n;
	unsigned status_seq[FD_MAX_STATUS_LOG]; /* d->seq at each status write */
	unsigned seq;                /* global event counter, status and queue_enable writes */

	/* fault knobs */
	int knob_no_features_ok;      /* device clears FEATURES_OK on write (does not accept features) */
	int knob_reset_never_acks;    /* write 0 to status does not reset */
	int knob_cfg_changes;         /* config_generation increments after every devcfg read */
	int knob_ignore_status_ack;   /* status writes are dropped entirely */

	unsigned reads, writes, bad_access;  /* bad_access: wrong width/out of range */
};

void fd_init(struct fakedev *d, uint64_t offered, uint16_t numq);
void fd_set_queue(struct fakedev *d, int idx, uint16_t size, uint16_t notify_off);

/* width 1,2,4,8; reads of unmodelled/out-of-range registers return all-ones and count bad_access */
uint64_t fd_read(struct fakedev *d, int region, uint32_t off, int width);
void fd_write(struct fakedev *d, int region, uint32_t off, int width, uint64_t val);

/* simple fake clock, the tests pass these through ax_virtio_ops now_us / delay_us */
struct fd_clock { uint64_t now; };
static inline uint64_t fd_now_us(struct fd_clock *c) { return c->now; }
static inline void fd_delay_us(struct fd_clock *c, uint32_t us) { c->now += us; }

#endif
