/* SPDX-License-Identifier: MIT */
/* MOCK: fake PCI bus model for host tests. This is NOT hardware. Owner: L01-W08.
 *
 * Implements the ax_pci_ops contract (see ax/pci.h): true-width config reads/writes,
 * absent device reads as all-ones, no read-modify-write by the backend. Each device has a 4 KiB
 * config space with per-byte write masks and write-1-to-clear masks, so BAR sizing, Status W1C,
 * read-only bits and bridge bus numbers behave like real silicon, not like plain RAM.
 *
 * Two views over the same bus:   fb_ops(fb)         ECAM, offsets 0..4095 (PCIe devices only >255)
 *                                fb_ops_legacy(fb)  0xCF8-style, offsets 0..255
 * Host only: uses calloc/free. Never linked into the kernel.
 */
#ifndef AX_TESTS_FAKEBUS_H
#define AX_TESTS_FAKEBUS_H

#if __has_include(<ax/pci.h>)
#include <ax/pci.h>
#else
/* Fallback copy of the contract until kernel/include/ax/pci.h (W01) lands. Same layout as the plan. */
#include <ax/types.h>
struct ax_pci_addr { u16 seg; u8 bus, dev, fn; };
struct ax_pci_ops {
	u32 (*read)(void *ctx, struct ax_pci_addr a, u16 off, u8 width);
	void (*write)(void *ctx, struct ax_pci_addr a, u16 off, u8 width, u32 val);
	void *ctx;
};
#endif

#include <stdint.h>

#define FB_MAX_DEVS   128
#define FB_CFG_SIZE   4096
#define FB_LOG_SIZE   256

/* BAR kinds for fb_set_bar */
#define FB_BAR_IO     0
#define FB_BAR_MEM32  1
#define FB_BAR_MEM64  2   /* occupies bar index n and n+1 */

struct fb_dev {
	struct ax_pci_addr addr;
	int pcie;                       /* extended space (>=256) visible; set by fb_add_ext_cap / fb_set_pcie */
	int is_bridge;
	uint8_t cfg[FB_CFG_SIZE];       /* current register values (backdoor-readable) */
	uint8_t wm[FB_CFG_SIZE];        /* per-byte writable bits */
	uint8_t w1c[FB_CFG_SIZE];       /* per-byte write-1-to-clear bits */
	uint8_t last_cap;               /* offset of last conventional cap, 0 if none */
	uint16_t last_ext;              /* offset of last extended cap, 0 if none */
	uint8_t next_cap_off;           /* allocation cursor */
	uint16_t next_ext_off;
};

struct fb_access {                  /* ring-buffer log entry */
	uint8_t is_write, width, valid; /* valid: device present and access legal */
	struct ax_pci_addr addr;
	uint16_t off;
	uint32_t val;                   /* value written, or value returned */
};

struct fakebus;
struct fb_view { struct fakebus *fb; int legacy; };

struct fakebus {
	struct fb_dev *dev[FB_MAX_DEVS];
	int ndev;
	int enforce_routing;            /* default 1: bus != 0 reachable only through programmed bridges */
	/* counters (reset with fb_stats_reset) */
	unsigned reads, writes, absent_reads, bad_access, unrouted;
	unsigned w1c_cleared;           /* writes that cleared a set write-1-to-clear bit (an RMW backend trips this) */
	unsigned reads_w[5], writes_w[5];   /* indexed by width 1,2,4 */
	struct fb_access log[FB_LOG_SIZE];
	unsigned log_n;                 /* total accesses logged (index = log_n % FB_LOG_SIZE) */
	struct fb_view ecam_view, legacy_view;   /* ctx for the two ops views */
};

/* lifecycle */
struct fakebus *fb_new(void);
void fb_free(struct fakebus *fb);
void fb_stats_reset(struct fakebus *fb);
void fb_set_routing(struct fakebus *fb, int enforce);

/* ---- builder API ---------------------------------------------------------------------------
 * All fb_add_* return the device (or NULL on bad args / table full / duplicate address).
 * class_code = class<<16 | subclass<<8 | prog_if.
 */
struct fb_dev *fb_add_dev(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn,
			  u16 vendor, u16 device, u32 class_code, u8 revision);
/* PCI-PCI bridge (header type 1, class 06:04). If preconfigured, primary/secondary/subordinate are
 * already programmed (primary = bus); otherwise they read 0 and software must assign them. */
struct fb_dev *fb_add_bridge(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn,
			     u16 vendor, u16 device, u8 secondary, u8 subordinate, int preconfigured);
/* Host bridge shorthand: 06:00 at the given address. */
struct fb_dev *fb_add_host_bridge(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn, u16 vendor, u16 device);

void fb_set_multifunction(struct fb_dev *d);                   /* header type bit 7 */
void fb_set_pcie(struct fb_dev *d);                            /* make 0x100..0xFFF visible */
void fb_set_subsys(struct fb_dev *d, u16 sub_vendor, u16 sub_device);
void fb_set_irq(struct fb_dev *d, u8 line, u8 pin);            /* line is rw, pin is ro */
/* Real BAR behaviour. size must be a power of two (>=16 mem, >=4 io); 0 clears the BAR (reads 0, ro).
 * MEM64 uses idx and idx+1. Bridges have only BAR0/1. Low flag bits are read-only. Returns 0 or -1. */
int fb_set_bar(struct fb_dev *d, int idx, int kind, u64 size, int prefetchable);
/* Preload a BAR's assigned address (as firmware would have). Masked to the size alignment. */
int fb_preassign_bar(struct fb_dev *d, int idx, u64 addr);

/* Capability chains. Body bytes are read-only by default (use fb_set_wmask). */
int fb_add_cap(struct fb_dev *d, u8 id, u8 len);               /* returns offset (>=0x40) or -1 */
int fb_add_ext_cap(struct fb_dev *d, u16 id, u8 version, u16 len); /* returns offset (>=0x100) or -1 */
int fb_add_msix(struct fb_dev *d, u16 table_size, u8 table_bir, u32 table_off, u8 pba_bir, u32 pba_off);
int fb_add_msi(struct fb_dev *d, int is64);
/* virtio vendor cap (id 0x09, len 16): cfg_type 1..5, bar, offset, length. */
int fb_add_virtio_cap(struct fb_dev *d, u8 cfg_type, u8 bar, u32 offset, u32 length);
/* Make cap/ext-cap `off` point at `next` (0 ends the chain). For loop / garbage tests. */
void fb_cap_set_next(struct fb_dev *d, int off, int next);
void fb_ext_cap_set_next(struct fb_dev *d, int off, int next);

/* Raw register control (backdoor, ignores masks and does not log) */
void fb_set_wmask(struct fb_dev *d, u16 off, u16 len, u8 mask);
void fb_set_w1c(struct fb_dev *d, u16 off, u16 len, u8 mask);
uint32_t fb_peek(const struct fb_dev *d, u16 off, int width);
void fb_poke(struct fb_dev *d, u16 off, int width, uint32_t val);
struct fb_dev *fb_find(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn);
void fb_remove(struct fakebus *fb, struct fb_dev *d);          /* device vanishes: reads all-ones */

/* Convenience topologies */
/* q35-like: host bridge 00:00.0 and one endpoint 00:01.0 vendor/device given (MOCK, not real q35). */
struct fakebus *fb_topology_simple(u16 vendor, u16 device, u32 class_code);

/* ---- ops views ---------------------------------------------------------------------------- */
struct ax_pci_ops fb_ops(struct fakebus *fb);          /* ECAM view, 4 KiB */
struct ax_pci_ops fb_ops_legacy(struct fakebus *fb);   /* legacy view, 256 B */

/* Access log helpers */
const struct fb_access *fb_log_at(const struct fakebus *fb, unsigned i);   /* i-th most recent, 0 = newest */

#endif
