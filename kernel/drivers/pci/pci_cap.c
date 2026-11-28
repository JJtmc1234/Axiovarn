/* SPDX-License-Identifier: GPL-3.0-only */
/* PCI capability parsing: legacy list, PCIe extended list, MSI, MSI-X, virtio vendor caps.
 * Read-only: nothing here writes config space (Status has write-1-to-clear bits).
 * Every chain walk is bounded and stops on a revisited offset, so malformed or
 * hostile config space cannot make any function here (or a caller loop over
 * ax_pci_next_vendor_cap) spin forever. */
#include <ax/types.h>
#include <ax/pci.h>

#include <ax/pci_ids.h>

#define CAP_STATUS_LIST   AX_PCI_STATUS_CAP_LIST
#define CAP_PTR_STD       AX_PCI_CAP_PTR
#define CAP_PTR_CARDBUS   0x14u   /* CardBus bridge header keeps its list pointer here */
#define CAP_MIN_OFF       0x40u
#define CAP_MAX_STEPS     ((int)AX_PCI_CAP_MAX_STEPS)
#define EXT_MIN_OFF       AX_PCI_EXT_CAP_START
#define EXT_MAX_OFF       0xFFCu
#define EXT_MAX_STEPS     ((int)AX_PCI_EXT_CAP_MAX_STEPS)
#define VIRTIO_CAP_MIN_LEN    16u
#define VIRTIO_NOTIFY_MIN_LEN 20u  /* notify cap carries notify_off_multiplier at +16 */

/* Output structs are written only on success (0/1 return); callers must not read them on failure.
 * A NULL device or output pointer is rejected (0 / -1) and nothing is dereferenced. */

/* Collect the legacy capability chain as unique offsets. Returns the count (0 when
 * there is no list). Stops at: bad pointer (<0x40 or >0xFC after masking), a revisited
 * offset, or CAP_MAX_STEPS. */
static int cap_chain(const struct ax_pci_dev *d, u8 *offs)
{
	u16 status = ax_pci_read16(d->addr, AX_PCI_STATUS);
	if (status == 0xFFFF || !(status & CAP_STATUS_LIST))
		return 0;
	u8 ptr = ax_pci_read8(d->addr, (d->header_type & 0x7F) == 2 ? CAP_PTR_CARDBUS : CAP_PTR_STD);
	int n = 0;
	for (int step = 0; step < CAP_MAX_STEPS; step++) {
		ptr &= 0xFC;
		if (ptr < CAP_MIN_OFF)
			break;
		bool seen = false;
		for (int i = 0; i < n; i++)
			if (offs[i] == ptr)
				seen = true;
		if (seen)
			break;
		offs[n++] = ptr;
		ptr = ax_pci_read8(d->addr, ptr + 1);
	}
	return n;
}

u16 ax_pci_find_cap(const struct ax_pci_dev *d, u8 cap_id)
{
	if (!d)
		return 0;
	u8 offs[CAP_MAX_STEPS];
	int n = cap_chain(d, offs);
	for (int i = 0; i < n; i++)
		if (ax_pci_read8(d->addr, offs[i]) == cap_id)
			return offs[i];
	return 0;
}

u16 ax_pci_find_ext_cap(const struct ax_pci_dev *d, u16 id)
{
	if (!d)
		return 0;
	/* Extended space exists only on PCIe functions, and only when the backend can reach it
	 * (ECAM); the legacy backend returns all-ones above 0xFF, which reads as "none". */
	if (!ax_pci_find_cap(d, AX_PCI_CAP_ID_EXP))
		return 0;
	u16 seen[EXT_MAX_STEPS];
	int n = 0;
	u16 off = EXT_MIN_OFF;
	for (int step = 0; step < EXT_MAX_STEPS; step++) {
		if (off < EXT_MIN_OFF || off > EXT_MAX_OFF || (off & 3))
			break;
		for (int i = 0; i < n; i++)
			if (seen[i] == off)
				return 0;
		seen[n++] = off;
		u32 hdr = ax_pci_read32(d->addr, off);
		if (hdr == 0 || hdr == 0xFFFFFFFFu)
			break;
		if ((u16)(hdr & 0xFFFF) == id)
			return off;
		off = (u16)((hdr >> 20) & 0xFFC);
	}
	return 0;
}

int ax_pci_msi_info(const struct ax_pci_dev *d, struct ax_pci_msi *out)
{
	if (!d || !out)
		return -1;
	u16 off = ax_pci_find_cap(d, AX_PCI_CAP_ID_MSI);
	if (!off)
		return -1;
	u16 ctrl = ax_pci_read16(d->addr, off + 2);
	out->cap_off = off;
	out->max_vectors = (u8)(1u << ((ctrl >> 1) & 7));      /* MMC: log2, 0..5 valid */
	out->enabled_vectors = (u8)(1u << ((ctrl >> 4) & 7));  /* MME */
	if (((ctrl >> 1) & 7) > 5)
		out->max_vectors = 32;
	if (((ctrl >> 4) & 7) > 5)
		out->enabled_vectors = 32;
	if (!(ctrl & 1))
		out->enabled_vectors = 0;
	out->is64 = (ctrl & 0x80) != 0;
	out->maskable = (ctrl & 0x100) != 0;
	return 0;
}

int ax_pci_msix_info(const struct ax_pci_dev *d, struct ax_pci_msix *out)
{
	if (!d || !out)
		return -1;
	u16 off = ax_pci_find_cap(d, AX_PCI_CAP_ID_MSIX);
	if (!off || off > 0xF4)                  /* needs bytes off..off+11 inside 256 */
		return -1;
	u16 ctrl = ax_pci_read16(d->addr, off + 2);
	u32 tbl = ax_pci_read32(d->addr, off + 4);
	u32 pba = ax_pci_read32(d->addr, off + 8);
	u8 tbir = tbl & 7, pbir = pba & 7;
	if (tbir > 5 || pbir > 5)                /* BIR 6,7 reserved */
		return -1;
	out->cap_off = off;
	out->table_size = (u16)((ctrl & 0x7FF) + 1);
	out->table_bar = tbir;
	out->table_off = tbl & ~7u;
	out->pba_bar = pbir;
	out->pba_off = pba & ~7u;
	return 0;
}

int ax_pci_next_vendor_cap(const struct ax_pci_dev *d, u16 prev, u16 *off)
{
	if (!d || !off)
		return 0;
	u8 offs[CAP_MAX_STEPS];
	int n = cap_chain(d, offs);
	int i = 0;
	if (prev) {
		for (i = 0; i < n && offs[i] != prev; i++)
			;
		if (i == n)
			return 0;        /* prev not on the chain: end, never restart */
		i++;
	}
	for (; i < n; i++) {
		if (ax_pci_read8(d->addr, offs[i]) == AX_PCI_CAP_ID_VNDR) {
			*off = offs[i];
			return 1;
		}
	}
	return 0;
}

int ax_pci_virtio_cap(const struct ax_pci_dev *d, u16 cap_off, struct ax_pci_virtio_cap *out)
{
	if (!d || !out)
		return -1;
	if (cap_off < CAP_MIN_OFF || cap_off > 0xF0 || (cap_off & 3))
		return -1;
	if (ax_pci_read8(d->addr, cap_off) != AX_PCI_CAP_ID_VNDR)
		return -1;
	u8 len = ax_pci_read8(d->addr, cap_off + 2);
	if (len < VIRTIO_CAP_MIN_LEN || cap_off + len > 0x100)
		return -1;
	u8 bar = ax_pci_read8(d->addr, cap_off + 4);
	if (bar > 5)
		return -1;
	out->cap_off = cap_off;
	out->cfg_type = ax_pci_read8(d->addr, cap_off + 3);
	out->bar = bar;
	out->offset = ax_pci_read32(d->addr, cap_off + 8);
	out->length = ax_pci_read32(d->addr, cap_off + 12);
	out->notify_mult = 0;
	if (out->cfg_type == AX_PCI_VIRTIO_CFG_NOTIFY) {
		if (len < VIRTIO_NOTIFY_MIN_LEN || cap_off + 20 > 0x100)
			return -1;   /* spec: notify cap is >= 20 bytes; no silent multiplier 0 */
		out->notify_mult = ax_pci_read32(d->addr, cap_off + 16);
	}
	return 0;
}
