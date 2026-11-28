/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_mmio_pci: real device MMIO through a 64-bit BAR above 512 GiB. Owner: L04-W06.
 * Needs ax_pci_init() done (runs from kmain after ax_pci_selftest) and a virtio-net-pci
 * device (-device virtio-net-pci); otherwise every case is SKIPped. Read-only apart from
 * setting PCI command MEM and the virtio common-cfg feature select register. */
#ifdef AXV_SELFTEST
#include "../arch/x86_64/test_axv.h"
#include <ax/mmio.h>
#include <ax/pci.h>
#include <ax/log.h>

unsigned axv_test_mmio_pci(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_mmio_pci");

	const struct ax_pci_dev *d = ax_pci_find(0x1af4, 0x1041, 0);   /* modern virtio-net */
	if (!d) {
		axv_skip(&s, "virtio_net_present");
		axv_end(&s);
		return 0;
	}
	axv_pass(&s, "virtio_net_present");

	/* Find the common-cfg capability (cfg_type 1) and its BAR. */
	struct ax_pci_virtio_cap vc;
	int have = 0;
	u16 off = 0;
	while (ax_pci_next_vendor_cap(d, off, &off) == 1) {
		if (ax_pci_virtio_cap(d, off, &vc) == 0 && vc.cfg_type == 1) {
			have = 1;
			break;
		}
	}
	axv_check(&s, "common_cfg_cap_found", have);
	if (!have) {
		axv_end(&s);
		return s.fail;
	}
	/* Read the BAR registers directly (config space, read-only): the kernel table is not
	 * guaranteed to carry probed BARs for this device. */
	uint16_t bo = (uint16_t)(0x10 + 4 * vc.bar);
	uint32_t lo = ax_pci_read32(d->addr, bo);
	uint64_t base = lo & ~0xFull;
	int is64 = (lo & 0x6) == 0x4;
	if (is64)
		base |= (uint64_t)ax_pci_read32(d->addr, (uint16_t)(bo + 4)) << 32;
	ax_log(AX_LOG_INFO, "mm_mmio_pci: common cfg bar=%u off=0x%x len=0x%x; bar raw=0x%x is64=%d base=0x%llx",
	       (unsigned)vc.bar, (unsigned)vc.offset, (unsigned)vc.length, (unsigned)lo, is64, (unsigned long long)base);
	axv_check(&s, "bar_is_mem64", is64 && base != 0);
	if (base < (512ull << 30))
		axv_skip(&s, "bar_above_512gib");   /* a BAR below the old limit does not prove the fix */
	else
		axv_pass(&s, "bar_above_512gib");

	ax_pci_enable(d, 0x2);   /* memory space decode (OVMF normally already set it) */
	volatile uint8_t *cc = ax_mmio_map(base + vc.offset, vc.length);
	axv_check(&s, "map_common_cfg_nonnull", cc != 0);
	if (cc) {
		*(volatile uint32_t *)(cc + 0x00) = 1;    /* device_feature_select = 1: features 63:32 */
		uint32_t hi = *(volatile uint32_t *)(cc + 0x04);
		axv_check(&s, "virtio_version_1_feature", (hi & 1u) != 0);   /* VIRTIO_F_VERSION_1 = bit 32 */
		uint16_t nq = *(volatile uint16_t *)(cc + 0x12);
		axv_check(&s, "num_queues_sane", nq >= 2 && nq <= 64);
		ax_mmio_unmap((void *)cc, vc.length);
	}
	axv_end(&s);
	return s.fail;
}
#endif
