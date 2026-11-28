/* SPDX-License-Identifier: MIT */
/* MOCK: fake xHCI controller for host tests. This is NOT hardware. Owner: L01-W08 (T031 slice B).
 *
 * Models the capability, operational, runtime and doorbell registers behind a read/write interface, a
 * scripted state machine (reset, run/halt, port reset, Enable Slot / Address Device / Configure Endpoint,
 * EP0 control transfers that DMA a scripted device descriptor) and an event ring written into DMA memory.
 * Guest memory is the fake physical arena of tests/host/dma/fake_phys.c (link it, and kernel/mm/dma.c if the
 * driver under test calls ax_dma_alloc). Time is fake: ax_xhci_hw.delay_us advances it, so bounded waits
 * finish instantly. A driver that never stops polling is killed after cfg.max_accesses (exit 3, "RUNAWAY").
 *
 * REGISTER-ACCESS ABSTRACTION (agreed with the xhci_core owner): the driver must reach registers only through
 * struct ax_xhci_hw below (offsets are bytes from the MMIO base, i.e. cap regs at 0). In the kernel build the
 * ops wrap readl/writel on the mapped BAR and a udelay; in host tests fx_hw(fx) supplies them.
 */
#ifndef AX_TESTS_FAKEXHCI_H
#define AX_TESTS_FAKEXHCI_H

#include <stddef.h>
#include <stdint.h>

#if __has_include(<ax/xhci_hw.h>)
#include <ax/xhci_hw.h>
#else
/* Fallback until the driver's header exists. Same layout as proposed to the driver owners. */
struct ax_xhci_hw {
	/* width is 1, 2, 4 or 8. 8 is only legal on the 64-bit registers (CRCR, DCBAAP, ERSTBA, ERDP). */
	uint64_t (*read)(void *ctx, uint32_t off, uint8_t width);
	void (*write)(void *ctx, uint32_t off, uint8_t width, uint64_t val);
	void (*delay_us)(void *ctx, uint32_t us);   /* advances time; every bounded wait must use it */
	uint64_t (*now_us)(void *ctx);              /* monotonic microseconds */
	void *ctx;
};
#endif

/* ---- register offsets (xHCI 1.1 spec) ------------------------------------------------------------ */
#define FX_CAPLENGTH   0x00u   /* u8 */
#define FX_HCIVERSION  0x02u   /* u16 */
#define FX_HCSPARAMS1  0x04u
#define FX_HCSPARAMS2  0x08u
#define FX_HCSPARAMS3  0x0Cu
#define FX_HCCPARAMS1  0x10u
#define FX_DBOFF       0x14u
#define FX_RTSOFF      0x18u
#define FX_HCCPARAMS2  0x1Cu
/* operational registers, add caplength (default 0x20) */
#define FX_USBCMD      0x00u
#define FX_USBSTS      0x04u
#define FX_PAGESIZE    0x08u
#define FX_DNCTRL      0x14u
#define FX_CRCR        0x18u   /* 64-bit */
#define FX_DCBAAP      0x30u   /* 64-bit */
#define FX_CONFIG      0x38u
#define FX_PORTSC(n)   (0x400u + 0x10u * ((n) - 1))   /* n = 1..max_ports; PORTPMSC +4, PORTLI +8, HLPMC +C */
/* runtime registers, add rtsoff; interrupter n */
#define FX_IMAN(n)     (0x20u + 0x20u * (n))
#define FX_IMOD(n)     (0x24u + 0x20u * (n))
#define FX_ERSTSZ(n)   (0x28u + 0x20u * (n))
#define FX_ERSTBA(n)   (0x30u + 0x20u * (n))   /* 64-bit */
#define FX_ERDP(n)     (0x38u + 0x20u * (n))   /* 64-bit */

/* USBCMD / USBSTS bits */
#define FX_CMD_RS      (1u << 0)
#define FX_CMD_HCRST   (1u << 1)
#define FX_CMD_INTE    (1u << 2)
#define FX_STS_HCH     (1u << 0)
#define FX_STS_HSE     (1u << 2)
#define FX_STS_EINT    (1u << 3)   /* RW1C */
#define FX_STS_CNR     (1u << 11)
/* CRCR */
#define FX_CRCR_RCS    (1ull << 0)
#define FX_CRCR_CS     (1ull << 1)
#define FX_CRCR_CA     (1ull << 2)
#define FX_CRCR_CRR    (1ull << 3)
/* PORTSC (RW1C bits: PED, CSC, PEC, WRC, OCC, PRC, PLC, CEC; writing PED=1 DISABLES the port) */
#define FX_PORTSC_CCS  (1u << 0)
#define FX_PORTSC_PED  (1u << 1)
#define FX_PORTSC_PR   (1u << 4)
#define FX_PORTSC_PLS_SHIFT 5
#define FX_PORTSC_PP   (1u << 9)
#define FX_PORTSC_SPEED_SHIFT 10
#define FX_PORTSC_CSC  (1u << 17)
#define FX_PORTSC_PEC  (1u << 18)
#define FX_PORTSC_WRC  (1u << 19)
#define FX_PORTSC_PRC  (1u << 21)
#define FX_PORTSC_PLC  (1u << 22)
#define FX_PORTSC_CEC  (1u << 23)
#define FX_PORTSC_RW1C (FX_PORTSC_PED | FX_PORTSC_CSC | FX_PORTSC_PEC | FX_PORTSC_WRC | (1u << 20) | FX_PORTSC_PRC | FX_PORTSC_PLC | FX_PORTSC_CEC)

/* TRB types */
#define FX_TRB_NORMAL 1
#define FX_TRB_SETUP 2
#define FX_TRB_DATA 3
#define FX_TRB_STATUS 4
#define FX_TRB_LINK 6
#define FX_TRB_EVDATA 7
#define FX_TRB_CMD_ENABLE_SLOT 9
#define FX_TRB_CMD_DISABLE_SLOT 10
#define FX_TRB_CMD_ADDRESS_DEVICE 11
#define FX_TRB_CMD_CONFIGURE_EP 12
#define FX_TRB_CMD_EVALUATE_CTX 13
#define FX_TRB_CMD_NOOP 23
#define FX_TRB_EV_TRANSFER 32
#define FX_TRB_EV_CMD_COMPLETION 33
#define FX_TRB_EV_PORT_STATUS 34

/* completion codes (xHCI 1.1 table 6-90) */
enum fx_cc {
	FX_CC_SUCCESS = 1, FX_CC_DATA_BUFFER = 2, FX_CC_BABBLE = 3, FX_CC_USB_TRANSACTION = 4, FX_CC_TRB = 5,
	FX_CC_STALL = 6, FX_CC_RESOURCE = 7, FX_CC_BANDWIDTH = 8, FX_CC_NO_SLOTS = 9, FX_CC_INVALID_STREAM = 10,
	FX_CC_SLOT_NOT_ENABLED = 11, FX_CC_EP_NOT_ENABLED = 12, FX_CC_SHORT_PACKET = 13, FX_CC_RING_UNDERRUN = 14,
	FX_CC_RING_OVERRUN = 15, FX_CC_PARAMETER = 17, FX_CC_CONTEXT_STATE = 19, FX_CC_EVENT_RING_FULL = 21,
	FX_CC_CMD_RING_STOPPED = 24, FX_CC_CMD_ABORTED = 25, FX_CC_STOPPED = 26,
};

/* PORTSC speed ids (protocol speed id values for the default speed map) */
enum fx_speed { FX_SPEED_NONE = 0, FX_SPEED_FULL = 1, FX_SPEED_LOW = 2, FX_SPEED_HIGH = 3, FX_SPEED_SUPER = 4 };

struct fakexhci;

/* ---- configuration (fx_cfg_default fills sane values: 8 slots, 1 interrupter, 4 ports, 32-byte contexts) ---- */
struct fx_cfg {
	uint8_t  max_slots;           /* HCSPARAMS1 MaxSlots, 1..255 */
	uint16_t max_intrs;           /* 1..1024 (only interrupter 0 has an event ring model) */
	uint8_t  max_ports;           /* 1..255 */
	int      ctx64;               /* HCCPARAMS1.CSZ: 1 = 64-byte contexts */
	int      ac64;                /* HCCPARAMS1.AC64 */
	uint8_t  erst_max_log2;       /* HCSPARAMS2 ERST Max: segments = 2^n (default 4 -> 16) */
	uint16_t scratchpads;         /* HCSPARAMS2 max scratchpad buffers; the driver must fill DCBAA[0] (checked) */
	uint32_t cap_len;             /* default 0x20 */
	uint32_t db_off, rts_off;     /* defaults 0x1000 and 0x2000 */
	uint32_t read_cost_us;        /* fake time spent per register read, default 1 */
	uint32_t hcrst_us;            /* time HCRST takes to complete, default 100 */
	uint32_t cnr_us;              /* extra time CNR stays set after reset, default 100 */
	int      legacy_handoff;      /* add a USB Legacy Support xECP at HCCPARAMS1.xECP; BIOS semaphore set at start */
	uint32_t bios_release_us;     /* BIOS drops its semaphore after this long once the OS sets its own; 0xFFFFFFFF never */
	uint64_t max_accesses;        /* runaway guard, default 5,000,000 */
	int      port_events;         /* post Port Status Change events (default 1) */
	uint32_t pagesize;            /* PAGESIZE register (bit n = 2^(12+n) bytes); default 1 = 4 KiB. 0 or 2 = no 4K support */
	int      hch_stuck;           /* fault: HCH never sets after R/S is cleared */
	int      xecp_layout;         /* 0 legacy-support cap first (needs legacy_handoff); 1 an unrelated Supported Protocol cap
	                               * first, legacy second (needs legacy_handoff); 2 only the Supported Protocol cap, no legacy */
	int      enforce_ac64;        /* with ac64 == 0 every DMA pointer above 4 GiB is a violation (off by default: identity-mapped
	                               * host tests have 64-bit "physical" addresses) */
	int      strict_order;        /* a 64-bit register written as two dwords must be written low then high; the spec text was
	                               * not checked offline, so this is a configurable strict mode, off by default */
	int      xecp_mode;           /* 0 normal; 1 endless xECP chain (no terminator); 2 xECP pointer beyond the MMIO window */
};
void fx_cfg_default(struct fx_cfg *c);

struct fakexhci *fx_new(const struct fx_cfg *cfg);   /* NULL cfg = defaults */
void fx_free(struct fakexhci *fx);
struct ax_xhci_hw fx_hw(struct fakexhci *fx);        /* the register interface handed to the driver */

/* ---- guest memory and kernel shims ---------------------------------------------------------------
 * By default the model translates guest physical addresses with fake_phys_phys_to_host (tests/host/dma/fake_phys.c).
 * A test whose mock ax_dma_alloc returns phys == host virtual address installs an identity map instead. */
typedef void *(*fx_phys_map_fn)(void *ctx, uint64_t phys, size_t len);   /* NULL if unmapped */
void fx_set_phys_map(struct fakexhci *fx, fx_phys_map_fn fn, void *ctx);
void *fx_phys_identity(void *ctx, uint64_t phys, size_t len);            /* ready-made identity map */

/* Optional kernel-name shims, compiled when fakexhci.c is built with -DFX_KERNEL_SHIMS: ax_udelay(us) and
 * ax_clock_us() forward to the fake selected here (NULL deselects). They advance/read the fake clock. */
void fx_set_current(struct fakexhci *fx);

/* ---- time ---------------------------------------------------------------------------------------- */
uint64_t fx_now_us(const struct fakexhci *fx);
void fx_advance(struct fakexhci *fx, uint32_t us);   /* same as the driver calling delay_us */

/* ---- ports (1-based) ----------------------------------------------------------------------------- */
enum fx_reset_mode {
	FX_PR_OK,        /* PR=1 completes after reset_us: PR clears, PED=1, PRC=1, PLS=U0, speed set */
	FX_PR_NEVER,     /* PR stays 1 forever */
	FX_PR_FAIL,      /* PR clears, PRC=1, PED=0, PLS=4 (Disabled): the port gave up */
	FX_PR_NOPED,     /* PR clears, PRC=1, PED=0, PLS=0 (U0): link looks fine but the port is not enabled */
	FX_PR_BADPLS,    /* PR clears, PRC=1, PED=1, PLS=5 (RxDetect): enabled but the link state is wrong */
};
/* Attach a device: CCS=1, CSC=1, speed, and a scripted 18-byte device descriptor. Returns 0 or -1. */
int  fx_port_attach(struct fakexhci *fx, int port, enum fx_speed speed, const uint8_t desc[18]);
void fx_port_detach(struct fakexhci *fx, int port);                   /* CCS=0, CSC=1 */
void fx_port_set_reset(struct fakexhci *fx, int port, enum fx_reset_mode m, uint32_t reset_us);
/* PORTSC speed field after a completed reset, any value 0..15 (incl. undefined ids such as 6). -1 = the attached speed. */
void fx_port_set_speed_after_reset(struct fakexhci *fx, int port, int speed_id);
/* The device answers GET_DESCRIPTOR(device) with only the first n bytes (short packet). Default 18. */
void fx_port_set_desc_len(struct fakexhci *fx, int port, uint8_t n);
/* The device STALLs every control request after N successful ones (N = 0: all). -1 disables (default). */
void fx_port_set_stall_after(struct fakexhci *fx, int port, int n);

/* ---- scripted results and fault injection -------------------------------------------------------- */
/* The next `count` commands of TRB type `trb_type` (0 = any) complete with `cc` instead of their real result.
 * The command still has its side effects only when cc == FX_CC_SUCCESS. */
void fx_script_cmd(struct fakexhci *fx, unsigned trb_type, enum fx_cc cc, int count);
/* The next `count` transfer events carry `cc` (and the data is still DMA'd unless cc is an error). */
void fx_script_xfer(struct fakexhci *fx, enum fx_cc cc, int count);
/* Enable Slot returns this slot id next (0 = allocate normally). */
void fx_script_slot_id(struct fakexhci *fx, uint8_t slot);
/* Like fx_script_slot_id but a literal value is forced, including 0 (Enable Slot then reports success with slot 0
 * and enables nothing). */
void fx_script_slot_id_force(struct fakexhci *fx, uint8_t slot);

enum fx_fault {
	FX_F_NO_CMD_EVENT,    /* the command EXECUTES (side effects happen) but its completion event is lost; the ring is idle (CRR=0), so a
	                       * later Command Abort is accepted with no cc 24 (counted in stats.ca_idle) */
	FX_F_NO_XFER_EVENT,   /* swallow the next transfer event */
	FX_F_BAD_CYCLE,       /* write the next event TRB with the WRONG cycle bit (the driver must not consume it) */
	FX_F_DUP_EVENT,       /* write the next event twice */
	FX_F_HSE,             /* Host System Error: set USBSTS.HSE, halt (HCH=1) */
	FX_F_EVENT_SLOT,      /* next transfer/command event carries slot id = arg instead of the real one */
	FX_F_EVENT_PTR,       /* next event's TRB pointer is replaced by arg (stale/unknown TRB) */
	FX_F_CMD_STUCK,       /* UNVERIFIED model (xHCI 4.6.1.2 from memory): the next command TRB reached is not executed: CRR stays 1 until Command Abort/Stop (xHCI 4.6.1.2) */
	FX_F_CMD_EVENT_AT_CA, /* the next command executes but its completion event is HELD (CRR=0, ring idle) and posted at the moment a
	                       * CRCR CA/CS write arrives, before the abort is considered: the race between a driver's late-completion
	                       * look and its Command Abort. The CA is then ignored (ca_idle) because the ring is idle. UNVERIFIED model. */
	FX_F_XFER_RESIDUAL,   /* next transfer event carries residual = arg (may exceed the request length) */
};
void fx_fault(struct fakexhci *fx, enum fx_fault kind, uint64_t arg, int count);
/* Write a raw event TRB (dwords 0..3, cycle bit taken from trb[3] bit 0 as given) at the event ring enqueue
 * position and advance it, honouring free space. Returns 0, or -1 if the ring is not set up or full.
 * Use for fuzzing and for events the model does not produce (port status change, etc.). */
int  fx_inject_event(struct fakexhci *fx, const uint32_t trb[4]);
/* Same but the cycle bit is forced to the ring's current producer cycle (a valid event). */
int  fx_inject_event_valid(struct fakexhci *fx, const uint32_t trb[4]);

/* ---- observation --------------------------------------------------------------------------------- */
struct fx_stats {
	uint64_t reads, writes;
	uint64_t bad_width;              /* accesses at an illegal width for the register */
	uint64_t bad_offset;             /* accesses to unimplemented/reserved offsets */
	uint64_t violations;             /* driver broke an xHCI rule (see fx_violation) */
	uint64_t doorbell_cmd, doorbell_slot;
	uint64_t cmds_done, xfers_done;
	uint64_t events_posted, events_dropped_full;
	uint64_t cmd_aborts;             /* Command Abort / Command Stop accepted while CRR=1 */
	uint64_t ca_idle;                /* CA or CS written while CRR=0 (ignored) */
	uint64_t port_disable_writes;    /* PORTSC writes with PED=1: a read-modify-write bug disables the port */
};
const struct fx_stats *fx_get_stats(const struct fakexhci *fx);
/* Rule violations are strings like "DB0 rung while HCH=1". Index 0..n-1, NULL past the end (first 32 kept). */
const char *fx_violation(const struct fakexhci *fx, unsigned i);
int  fx_running(const struct fakexhci *fx);                        /* USBCMD.RS and not halted */
uint32_t fx_peek_op(const struct fakexhci *fx, uint32_t off);      /* backdoor: no time, no log */
uint32_t fx_peek_cap(const struct fakexhci *fx, uint32_t off);
uint32_t fx_peek_portsc(const struct fakexhci *fx, int port);
int  fx_slot_enabled(const struct fakexhci *fx, int slot);
int  fx_slot_state(const struct fakexhci *fx, int slot);           /* 0 disabled/enabled, 1 default, 2 addressed */
int  fx_event_ring_enqueue_index(const struct fakexhci *fx);       /* TRB index within the ring (all segments) */
int  fx_event_ring_cycle(const struct fakexhci *fx);               /* current producer cycle state */

/* What Address Device received (one record per Address Device command, oldest first) */
struct fx_addr_record {
	uint8_t  slot_id;
	int      bsr;                  /* Block Set Address Request bit */
	uint64_t input_ctx_phys;
	uint32_t drop_flags, add_flags;      /* input control context */
	uint8_t  slot_ctx[64];               /* raw slot context as the driver wrote it (first 32 or 64 bytes valid) */
	uint8_t  ep0_ctx[64];                /* raw EP0 context */
	/* decoded from the raw bytes */
	uint32_t route_string;               /* slot ctx dword0 bits 19:0 */
	uint8_t  speed;                      /* dword0 bits 23:20 */
	uint8_t  context_entries;            /* dword0 bits 31:27 */
	uint8_t  root_hub_port;              /* dword1 bits 23:16 */
	uint8_t  ep_type;                    /* ep0 dword1 bits 5:3 (4 = control) */
	uint8_t  cerr;                       /* ep0 dword1 bits 2:1 */
	uint16_t max_packet;                 /* ep0 dword1 bits 31:16 */
	uint64_t tr_dequeue;                 /* ep0 dwords 2-3 with the DCS bit cleared */
	int      dcs;                        /* ep0 dword2 bit 0 */
	enum fx_cc result;                   /* completion code the model returned */
};
unsigned fx_addr_count(const struct fakexhci *fx);
const struct fx_addr_record *fx_addr_get(const struct fakexhci *fx, unsigned i);

#endif
