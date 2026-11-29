/* SPDX-License-Identifier: GPL-3.0-only */
/* xhci_regs.h - xHCI register offsets and bit fields (internal to kernel/drivers/usb).
 * Written from the xHCI 1.2 specification tables (5.3 capability, 5.4 operational, 7 extended capabilities).
 * All offsets are bytes. Capability registers start at the BAR base; the operational registers at CAPLENGTH. */
#ifndef XHCI_REGS_H
#define XHCI_REGS_H

/* capability registers (offset from BAR base) */
#define XHCI_CAP_LEN_VER     0x00u   /* dword: CAPLENGTH 7:0, HCIVERSION 31:16 (read as one dword) */
#define XHCI_CAP_HCSPARAMS1  0x04u
#define XHCI_CAP_HCSPARAMS2  0x08u
#define XHCI_CAP_HCSPARAMS3  0x0Cu
#define XHCI_CAP_HCCPARAMS1  0x10u
#define XHCI_CAP_DBOFF       0x14u
#define XHCI_CAP_RTSOFF      0x18u
#define XHCI_CAP_MIN_LEN     0x1Cu   /* smallest legal CAPLENGTH (0x20 with HCCPARAMS2) */

#define XHCI_HCS1_SLOTS(v)   ((v) & 0xFFu)
#define XHCI_HCS1_INTRS(v)   (((v) >> 8) & 0x7FFu)
#define XHCI_HCS1_PORTS(v)   (((v) >> 24) & 0xFFu)
/* HCSPARAMS2: scratchpad count is split: Hi in 25:21, Lo in 31:27 */
#define XHCI_HCS2_SCRATCH(v) (((((v) >> 21) & 0x1Fu) << 5) | (((v) >> 27) & 0x1Fu))
#define XHCI_HCC1_AC64       (1u << 0)
#define XHCI_HCC1_CSZ        (1u << 2)
#define XHCI_HCC1_XECP(v)    (((v) >> 16) & 0xFFFFu)   /* in dwords from the BAR base */

/* operational registers (offset from CAPLENGTH) */
#define XHCI_OP_USBCMD       0x00u
#define XHCI_OP_USBSTS       0x04u
#define XHCI_OP_PAGESIZE     0x08u
#define XHCI_OP_DNCTRL       0x14u
#define XHCI_OP_CRCR         0x18u   /* 64 bit */
#define XHCI_OP_DCBAAP       0x30u   /* 64 bit */
#define XHCI_OP_CONFIG       0x38u
#define XHCI_OP_PORTSC_BASE  0x400u  /* port n (0-based) at 0x400 + 0x10*n: PORTSC, PORTPMSC, PORTLI, PORTHLPMC */
#define XHCI_OP_PORT_STRIDE  0x10u

#define XHCI_CMD_RS          (1u << 0)
#define XHCI_CMD_HCRST       (1u << 1)
#define XHCI_CMD_INTE        (1u << 2)
#define XHCI_STS_HCH         (1u << 0)
#define XHCI_STS_HSE         (1u << 2)
#define XHCI_STS_CNR         (1u << 11)
#define XHCI_STS_HCE         (1u << 12)

/* runtime registers (offset from RTSOFF): interrupter n at 0x20 + 0x20*n */
#define XHCI_RT_IR0          0x20u
#define XHCI_IR_SIZE         0x20u

/* extended capabilities: dword 0 = ID 7:0, next pointer (in dwords) 15:8 */
#define XHCI_XCAP_ID(v)      ((v) & 0xFFu)
#define XHCI_XCAP_NEXT(v)    (((v) >> 8) & 0xFFu)
#define XHCI_XCAP_LEGACY     1u
#define XHCI_LEGSUP_BIOS     (1u << 16)   /* HC BIOS owned semaphore */
#define XHCI_LEGSUP_OS       (1u << 24)   /* HC OS owned semaphore */
/* USB Legacy Support Control/Status at +4: bits that stay as read (reserved), SMI enables get cleared,
 * and the RW1C status bits 31:29 are written as 1 to acknowledge them. */
#define XHCI_LEGCTL_KEEP     ((0x3u << 1) | (0xFFu << 5) | (0x7u << 17))
#define XHCI_LEGCTL_EVENTS   (0x7u << 29)

/* PORTSC (slice W07 uses these through xhci_portsc_update) */
#define XHCI_PORTSC_CCS      (1u << 0)
#define XHCI_PORTSC_PED      (1u << 1)    /* RW1CS: writing 1 DISABLES the port */
#define XHCI_PORTSC_PR       (1u << 4)    /* RW1S */
#define XHCI_PORTSC_PP       (1u << 9)
#define XHCI_PORTSC_LWS      (1u << 16)   /* write strobe for PLS: never set by a preserving write */
#define XHCI_PORTSC_CSC      (1u << 17)
#define XHCI_PORTSC_PEC      (1u << 18)
#define XHCI_PORTSC_WRC      (1u << 19)
#define XHCI_PORTSC_OCC      (1u << 20)
#define XHCI_PORTSC_PRC      (1u << 21)
#define XHCI_PORTSC_PLC      (1u << 22)
#define XHCI_PORTSC_CEC      (1u << 23)
#define XHCI_PORTSC_WPR      (1u << 31)   /* RW1S */
#define XHCI_PORTSC_CHANGE   (XHCI_PORTSC_CSC | XHCI_PORTSC_PEC | XHCI_PORTSC_WRC | XHCI_PORTSC_OCC | \
                              XHCI_PORTSC_PRC | XHCI_PORTSC_PLC | XHCI_PORTSC_CEC)
/* Read-write-sticky bits a read-modify-write must carry over: PLS 8:5, PP 9, PIC 15:14, WCE/WDE/WOE 27:25. */
#define XHCI_PORTSC_PRESERVE 0x0E00C3E0u
#endif
