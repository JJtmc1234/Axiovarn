/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_PCI_IDS_H
#define AX_PCI_IDS_H

/* PCI constants: config space offsets, command/status bits, class codes, capability IDs.
 * Pure macros, no includes, so it is usable from kernel and host code alike.
 * Source: PCI Local Bus Spec 3.0, PCI-to-PCI Bridge Spec 1.2, PCIe Base Spec. */

/* ---- Config space size ---- */
#define AX_PCI_CFG_LEGACY_SIZE   0x100u
#define AX_PCI_CFG_EXT_SIZE      0x1000u

/* ---- Common header (type 0 and 1), offsets ---- */
#define AX_PCI_VENDOR_ID         0x00u  /* u16 */
#define AX_PCI_DEVICE_ID         0x02u  /* u16 */
#define AX_PCI_COMMAND           0x04u  /* u16 */
#define AX_PCI_STATUS            0x06u  /* u16, has write-1-to-clear bits */
#define AX_PCI_REVISION_ID       0x08u  /* u8 */
#define AX_PCI_PROG_IF           0x09u  /* u8 */
#define AX_PCI_SUBCLASS          0x0Au  /* u8 */
#define AX_PCI_CLASS             0x0Bu  /* u8 */
#define AX_PCI_CLASS_REV         0x08u  /* u32: class<<24 | subclass<<16 | prog_if<<8 | rev */
#define AX_PCI_CACHE_LINE_SIZE   0x0Cu  /* u8 */
#define AX_PCI_LATENCY_TIMER     0x0Du  /* u8 */
#define AX_PCI_HEADER_TYPE       0x0Eu  /* u8 */
#define AX_PCI_BIST              0x0Fu  /* u8 */
#define AX_PCI_BAR0              0x10u  /* u32, 6 BARs, 4 bytes apart (type 0) */
#define AX_PCI_BAR(n)            (AX_PCI_BAR0 + 4u * (unsigned)(n))
#define AX_PCI_CARDBUS_CIS       0x28u  /* u32, type 0 */
#define AX_PCI_SUBSYS_VENDOR_ID  0x2Cu  /* u16, type 0 */
#define AX_PCI_SUBSYS_ID         0x2Eu  /* u16, type 0 */
#define AX_PCI_ROM_ADDRESS       0x30u  /* u32, type 0 */
#define AX_PCI_CAP_PTR           0x34u  /* u8, valid if status bit 4 */
#define AX_PCI_INTERRUPT_LINE    0x3Cu  /* u8 */
#define AX_PCI_INTERRUPT_PIN     0x3Du  /* u8: 0 none, 1=INTA .. 4=INTD */
#define AX_PCI_MIN_GNT           0x3Eu  /* u8, type 0 */
#define AX_PCI_MAX_LAT           0x3Fu  /* u8, type 0 */

/* ---- Type 1 (PCI-PCI bridge) header ---- */
#define AX_PCI_BRIDGE_BAR0       0x10u  /* 2 BARs only: 0x10, 0x14 */
#define AX_PCI_PRIMARY_BUS       0x18u  /* u8 */
#define AX_PCI_SECONDARY_BUS     0x19u  /* u8 */
#define AX_PCI_SUBORDINATE_BUS   0x1Au  /* u8 */
#define AX_PCI_SEC_LATENCY_TIMER 0x1Bu  /* u8 */
#define AX_PCI_IO_BASE           0x1Cu  /* u8 */
#define AX_PCI_IO_LIMIT          0x1Du  /* u8 */
#define AX_PCI_SEC_STATUS        0x1Eu  /* u16 */
#define AX_PCI_MEMORY_BASE       0x20u  /* u16 */
#define AX_PCI_MEMORY_LIMIT      0x22u  /* u16 */
#define AX_PCI_PREF_MEMORY_BASE  0x24u  /* u16 */
#define AX_PCI_PREF_MEMORY_LIMIT 0x26u  /* u16 */
#define AX_PCI_PREF_BASE_UPPER32 0x28u  /* u32 */
#define AX_PCI_PREF_LIMIT_UPPER32 0x2Cu /* u32 */
#define AX_PCI_IO_BASE_UPPER16   0x30u  /* u16 */
#define AX_PCI_IO_LIMIT_UPPER16  0x32u  /* u16 */
#define AX_PCI_BRIDGE_ROM_ADDRESS 0x38u /* u32 */
#define AX_PCI_BRIDGE_CONTROL    0x3Eu  /* u16 */

/* ---- Command register bits (offset 0x04) ---- */
#define AX_PCI_CMD_IO            0x0001u  /* I/O space decode */
#define AX_PCI_CMD_MEM           0x0002u  /* memory space decode */
#define AX_PCI_CMD_MASTER        0x0004u  /* bus master */
#define AX_PCI_CMD_SPECIAL       0x0008u
#define AX_PCI_CMD_INVALIDATE    0x0010u
#define AX_PCI_CMD_VGA_PALETTE   0x0020u
#define AX_PCI_CMD_PARITY        0x0040u
#define AX_PCI_CMD_WAIT          0x0080u
#define AX_PCI_CMD_SERR          0x0100u
#define AX_PCI_CMD_FAST_BACK     0x0200u
#define AX_PCI_CMD_INTX_DISABLE  0x0400u

/* ---- Status register bits (offset 0x06). Bits marked W1C clear when written as 1. ---- */
#define AX_PCI_STATUS_IMM_READY  0x0001u
#define AX_PCI_STATUS_INTX       0x0008u  /* read-only: INTx asserted */
#define AX_PCI_STATUS_CAP_LIST   0x0010u  /* read-only: capability list present */
#define AX_PCI_STATUS_66MHZ      0x0020u
#define AX_PCI_STATUS_FAST_B2B   0x0080u
#define AX_PCI_STATUS_MASTER_PAR 0x0100u  /* W1C */
#define AX_PCI_STATUS_DEVSEL     0x0600u  /* read-only timing field */
#define AX_PCI_STATUS_SIG_TABORT 0x0800u  /* W1C */
#define AX_PCI_STATUS_REC_TABORT 0x1000u  /* W1C */
#define AX_PCI_STATUS_REC_MABORT 0x2000u  /* W1C */
#define AX_PCI_STATUS_SIG_SERR   0x4000u  /* W1C */
#define AX_PCI_STATUS_DET_PARITY 0x8000u  /* W1C */
#define AX_PCI_STATUS_W1C_MASK   0xF900u  /* all W1C bits above */

/* ---- Header type register (offset 0x0E) ---- */
#define AX_PCI_HDR_TYPE_MASK     0x7Fu
#define AX_PCI_HDR_TYPE_NORMAL   0x00u  /* endpoint, 6 BARs */
#define AX_PCI_HDR_TYPE_BRIDGE   0x01u  /* PCI-PCI bridge, 2 BARs */
#define AX_PCI_HDR_TYPE_CARDBUS  0x02u
#define AX_PCI_HDR_MULTIFUNC     0x80u  /* bit 7: device has functions 1..7 */

/* ---- BAR encoding ---- */
#define AX_PCI_BAR_SPACE_IO      0x01u  /* bit 0: 1 = I/O, 0 = memory */
#define AX_PCI_BAR_IO_MASK       0xFFFFFFFCu
#define AX_PCI_BAR_MEM_TYPE_MASK 0x06u  /* bits 2:1 */
#define AX_PCI_BAR_MEM_TYPE_32   0x00u
#define AX_PCI_BAR_MEM_TYPE_1M   0x02u  /* legacy, below 1 MiB */
#define AX_PCI_BAR_MEM_TYPE_64   0x04u
#define AX_PCI_BAR_MEM_PREFETCH  0x08u  /* bit 3 */
#define AX_PCI_BAR_MEM_MASK      0xFFFFFFF0u
#define AX_PCI_ROM_ENABLE        0x00000001u

/* ---- Class codes. Base class is bits 23:16 of ax_pci_dev.class_code ---- */
#define AX_PCI_CLASS_OLD         0x00u
#define AX_PCI_CLASS_STORAGE     0x01u
#define AX_PCI_CLASS_NETWORK     0x02u
#define AX_PCI_CLASS_DISPLAY     0x03u
#define AX_PCI_CLASS_MULTIMEDIA  0x04u
#define AX_PCI_CLASS_MEMORY      0x05u
#define AX_PCI_CLASS_BRIDGE      0x06u
#define AX_PCI_CLASS_COMM        0x07u
#define AX_PCI_CLASS_SYSTEM      0x08u
#define AX_PCI_CLASS_INPUT       0x09u
#define AX_PCI_CLASS_DOCKING     0x0Au
#define AX_PCI_CLASS_PROCESSOR   0x0Bu
#define AX_PCI_CLASS_SERIAL      0x0Cu
#define AX_PCI_CLASS_WIRELESS    0x0Du
#define AX_PCI_CLASS_OTHER       0xFFu

/* class_code = class<<16 | subclass<<8 | prog_if */
#define AX_PCI_CC(cls, sub, pif) \
    (((unsigned)(cls) << 16) | ((unsigned)(sub) << 8) | (unsigned)(pif))
#define AX_PCI_CC_CLASS(cc)      (((cc) >> 16) & 0xFFu)
#define AX_PCI_CC_SUBCLASS(cc)   (((cc) >> 8) & 0xFFu)
#define AX_PCI_CC_PROGIF(cc)     ((cc) & 0xFFu)
/* masks for ax_pci_find_class */
#define AX_PCI_CC_MASK_CLASS     0xFF0000u
#define AX_PCI_CC_MASK_SUB       0xFFFF00u
#define AX_PCI_CC_MASK_ALL       0xFFFFFFu

/* Common full class codes (class, subclass, prog_if) */
#define AX_PCI_CC_STORAGE_SCSI   AX_PCI_CC(0x01, 0x00, 0x00)
#define AX_PCI_CC_STORAGE_IDE    AX_PCI_CC(0x01, 0x01, 0x00)
#define AX_PCI_CC_STORAGE_SATA   AX_PCI_CC(0x01, 0x06, 0x00)
#define AX_PCI_CC_STORAGE_AHCI   AX_PCI_CC(0x01, 0x06, 0x01)
#define AX_PCI_CC_STORAGE_NVME   AX_PCI_CC(0x01, 0x08, 0x02)
#define AX_PCI_CC_STORAGE_OTHER  AX_PCI_CC(0x01, 0x80, 0x00)
#define AX_PCI_CC_NET_ETHERNET   AX_PCI_CC(0x02, 0x00, 0x00)
#define AX_PCI_CC_DISPLAY_VGA    AX_PCI_CC(0x03, 0x00, 0x00)
#define AX_PCI_CC_DISPLAY_OTHER  AX_PCI_CC(0x03, 0x80, 0x00)
#define AX_PCI_CC_BRIDGE_HOST    AX_PCI_CC(0x06, 0x00, 0x00)
#define AX_PCI_CC_BRIDGE_ISA     AX_PCI_CC(0x06, 0x01, 0x00)
#define AX_PCI_CC_BRIDGE_PCI     AX_PCI_CC(0x06, 0x04, 0x00)
#define AX_PCI_CC_BRIDGE_PCI_SUB AX_PCI_CC(0x06, 0x04, 0x01)  /* subtractive decode */
#define AX_PCI_CC_BRIDGE_OTHER   AX_PCI_CC(0x06, 0x80, 0x00)
#define AX_PCI_CC_SERIAL_USB_XHCI AX_PCI_CC(0x0C, 0x03, 0x30)
#define AX_PCI_CC_SERIAL_USB_EHCI AX_PCI_CC(0x0C, 0x03, 0x20)

/* ---- Well-known vendor/device IDs ---- */
#define AX_PCI_VENDOR_NONE       0xFFFFu  /* absent device reads all-ones */
#define AX_PCI_VENDOR_INTEL      0x8086u
#define AX_PCI_VENDOR_VIRTIO     0x1AF4u  /* Red Hat / virtio */
#define AX_PCI_DEV_Q35_HOST      0x29C0u  /* Intel 82G33/Q35 host bridge (QEMU) */
#define AX_PCI_DEV_VIRTIO_BLK_LEGACY 0x1001u  /* transitional */
#define AX_PCI_DEV_VIRTIO_BLK_MODERN 0x1042u  /* 0x1040 + device type 2 */

/* ---- Capability IDs (standard list, config space < 0x100) ---- */
#define AX_PCI_CAP_ID_PM         0x01u
#define AX_PCI_CAP_ID_AGP        0x02u
#define AX_PCI_CAP_ID_VPD        0x03u
#define AX_PCI_CAP_ID_SLOTID     0x04u
#define AX_PCI_CAP_ID_MSI        0x05u
#define AX_PCI_CAP_ID_CHSWP      0x06u
#define AX_PCI_CAP_ID_PCIX       0x07u
#define AX_PCI_CAP_ID_HT         0x08u
#define AX_PCI_CAP_ID_VNDR       0x09u  /* vendor specific (virtio uses this) */
#define AX_PCI_CAP_ID_DBG        0x0Au
#define AX_PCI_CAP_ID_CCRC       0x0Bu
#define AX_PCI_CAP_ID_HOTPLUG    0x0Cu
#define AX_PCI_CAP_ID_SSVID      0x0Du
#define AX_PCI_CAP_ID_AGP3       0x0Eu
#define AX_PCI_CAP_ID_SECDEV     0x0Fu
#define AX_PCI_CAP_ID_EXP        0x10u  /* PCI Express */
#define AX_PCI_CAP_ID_MSIX       0x11u
#define AX_PCI_CAP_ID_SATA       0x12u
#define AX_PCI_CAP_ID_AF         0x13u
/* Capability header: id at +0, next pointer at +1; pointer's low 2 bits are reserved. */
#define AX_PCI_CAP_LIST_ID       0u
#define AX_PCI_CAP_LIST_NEXT     1u
#define AX_PCI_CAP_PTR_MASK      0xFCu
#define AX_PCI_CAP_MAX_STEPS     48u  /* (0x100 - 0x40) / 4 = 48 headers at most */

/* ---- PCIe extended capabilities (config offset >= 0x100) ---- */
#define AX_PCI_EXT_CAP_START     0x100u
#define AX_PCI_EXT_CAP_ID(hdr)   ((hdr) & 0xFFFFu)
#define AX_PCI_EXT_CAP_VER(hdr)  (((hdr) >> 16) & 0xFu)
#define AX_PCI_EXT_CAP_NEXT(hdr) (((hdr) >> 20) & 0xFFCu)
#define AX_PCI_EXT_CAP_MAX_STEPS 960u /* (0x1000 - 0x100) / 4 = 960 headers at most */
#define AX_PCI_EXT_CAP_AER      0x0001u
#define AX_PCI_EXT_CAP_VC       0x0002u
#define AX_PCI_EXT_CAP_DSN      0x0003u
#define AX_PCI_EXT_CAP_PWR      0x0004u
#define AX_PCI_EXT_CAP_ACS      0x000Du
#define AX_PCI_EXT_CAP_ARI      0x000Eu
#define AX_PCI_EXT_CAP_SRIOV    0x0010u

/* ---- MSI capability layout (offsets relative to cap) ---- */
#define AX_PCI_MSI_FLAGS         2u   /* u16 */
#define AX_PCI_MSI_FLAGS_ENABLE  0x0001u
#define AX_PCI_MSI_FLAGS_QMASK   0x000Eu  /* multiple message capable (log2) */
#define AX_PCI_MSI_FLAGS_QSIZE   0x0070u  /* multiple message enable (log2) */
#define AX_PCI_MSI_FLAGS_64BIT   0x0080u
#define AX_PCI_MSI_FLAGS_MASKBIT 0x0100u

/* ---- MSI-X capability layout (offsets relative to cap) ---- */
#define AX_PCI_MSIX_FLAGS        2u   /* u16 */
#define AX_PCI_MSIX_FLAGS_QSIZE  0x07FFu  /* table size - 1 */
#define AX_PCI_MSIX_FLAGS_MASKALL 0x4000u
#define AX_PCI_MSIX_FLAGS_ENABLE 0x8000u
#define AX_PCI_MSIX_TABLE        4u   /* u32: BIR in bits 2:0, offset in bits 31:3 */
#define AX_PCI_MSIX_PBA          8u   /* u32: same encoding */
#define AX_PCI_MSIX_BIR_MASK     0x7u
#define AX_PCI_MSIX_OFF_MASK     0xFFFFFFF8u
#define AX_PCI_MSIX_ENTRY_SIZE   16u

/* ---- virtio vendor capability (cap id 0x09), offsets relative to cap ---- */
#define AX_PCI_VIRTIO_CAP_LEN       2u  /* u8: cap length */
#define AX_PCI_VIRTIO_CAP_CFG_TYPE  3u  /* u8 */
#define AX_PCI_VIRTIO_CAP_BAR       4u  /* u8 */
#define AX_PCI_VIRTIO_CAP_OFFSET    8u  /* u32 */
#define AX_PCI_VIRTIO_CAP_LENGTH    12u /* u32 */
#define AX_PCI_VIRTIO_CFG_COMMON    1u
#define AX_PCI_VIRTIO_CFG_NOTIFY    2u
#define AX_PCI_VIRTIO_CFG_ISR       3u
#define AX_PCI_VIRTIO_CFG_DEVICE    4u
#define AX_PCI_VIRTIO_CFG_PCI       5u

/* ---- Legacy config mechanism #1 (x86 ports) ---- */
#define AX_PCI_CONFIG_ADDRESS    0xCF8u
#define AX_PCI_CONFIG_DATA       0xCFCu
#define AX_PCI_CONFIG_ENABLE     0x80000000u

#endif
