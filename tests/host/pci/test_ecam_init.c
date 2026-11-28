// SPDX-License-Identifier: MIT
/* MOCK test of ax_pci_init() with the REAL pci_mcfg/pci_ecam/pci_enum/pci_bar/pci_legacy code.
 * Case 1 is L01-W12's reproducer (review finding f3):
 * MCFG parses but every ECAM mapping fails, so ECAM reads all-ones; init must fall back to legacy.
 * Case 2: ECAM works and finds the host bridge, so there is no fallback.
 * Firmware tables, ECAM memory and the legacy ports are all hand-built mocks (see ecam_head.inc). */
/* AXSRC: kernel/drivers/pci/pci_mcfg.c kernel/drivers/pci/pci_ecam.c kernel/drivers/pci/pci_init.c kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_access.c kernel/drivers/pci/pci_legacy.c */
/* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
#include "ecam_head.inc"
#include "fakebus.h"
#include "fakebus_ports.h"

int ax_pci_init(void);

int main(void)
{
	struct fakebus *fb = fb_new();
	int rc;
	const struct ax_pci_dev *f;

	printf("MOCK TEST ax_pci_init ECAM fallback (real mcfg/ecam/init code, mock memory and ports)\n");
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	fb_ports_attach(fb);                       /* legacy 0xCF8/0xCFC sees 2 devices */
	build(2, 1, good);                         /* valid MCFG, seg 0 buses 0-15 */
	mock_rsdp = P(0);

	/* 1 (W12 f3): every ax_mmio_map fails -> ECAM enumerates nothing -> legacy */
	mm_fail = 1;
	rc = ax_pci_init();
	f = ax_pci_find(0x1af4, 0x1042, 0);
	CHECK(rc == 0);
	CHECK(f != NULL);
	CHECK(!strcmp(ax_pci_backend_name(), "legacy"));
	CHECK(fb_ports_count() > 0);               /* legacy ports really were used */

	/* 2: ECAM memory works and holds a host bridge at 00:00.0 (all other functions absent) */
	ecam_buf = malloc((size_t)ECAM_BUSES << 20);
	memset(ecam_buf, 0xFF, (size_t)ECAM_BUSES << 20);
	put16(ecam_buf + 0x00, 0x8086);
	put16(ecam_buf + 0x02, 0x29c0);
	put32(ecam_buf + 0x08, 0x06000000u);       /* class 06:00:00, revision 0 */
	ecam_buf[0x0e] = 0;
	mm_fail = 0;
	ax_pci_ecam_shutdown();
	unsigned before = fb_ports_count();
	rc = ax_pci_init();
	CHECK(rc == 0);
	CHECK(!strcmp(ax_pci_backend_name(), "ecam"));
	CHECK(ax_pci_find(0x8086, 0x29c0, 0) != NULL);
	CHECK(ax_pci_find(0x1af4, 0x1042, 0) == NULL);   /* only what ECAM memory holds */
	CHECK(fb_ports_count() == before);               /* no legacy port access, no fallback */

	free(ecam_buf);
	ax_pci_ecam_shutdown();
	fb_free(fb);
	printf("MOCK TEST result: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
