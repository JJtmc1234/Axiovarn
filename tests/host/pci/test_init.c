// SPDX-License-Identifier: MIT
/* MOCK test of ax_pci_init(): real pci_init/pci_enum/pci_bar/pci_legacy code. ax_pci_ecam_init is a
 * STUB here (W03's real MCFG/ECAM code is tested in tests/host/pci_ecam); it either fails (legacy fallback,
 * emulated 0xCF8/0xCFC ports) or hands back the fake bus's ECAM view with a region count. So this tests
 * init's backend selection, not W03's parser. */
/* AXSRC: kernel/drivers/pci/pci_init.c kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_bar.c kernel/drivers/pci/pci_access.c kernel/drivers/pci/pci_legacy.c */
/* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "fbtest.h"
#include "fakebus.h"
#include "fakebus_ports.h"
#include "../../../kernel/drivers/pci/pci_ecam.h"   /* AX_MCFG_E_* */

int ax_pci_init(void);

/* pci_bar.c links ax_pci_map_bar -> ax_mmio_map; init never maps, so a stub that refuses is honest. */
void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return NULL; }

static int ecam_result;           /* what the stub returns: >0 success, <=0 failure */
static struct fakebus *ecam_fb;

int ax_pci_ecam_init(struct ax_pci_ops *ops)
{
	if (ecam_result > 0)
		*ops = fb_ops(ecam_fb);
	return ecam_result;
}

static char logbuf[4096];
static int logn;

void printk(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	if (logn < (int)sizeof logbuf - 256)
		logn += vsnprintf(logbuf + logn, sizeof logbuf - logn, fmt, ap);
	va_end(ap);
}

static int has(const char *s) { return strstr(logbuf, s) != NULL; }

int main(void)
{
	FBT_BEGIN("ax_pci_init (backend selection)");
	struct fakebus *fb = fb_new();
	struct fb_dev *nic;
	const struct ax_pci_dev *f;

	CHECK_EQ(strcmp(ax_pci_backend_name(), "none"), 0);   /* before init */

	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	nic = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
	fb_set_bar(nic, 0, FB_BAR_MEM32, 0x1000, 0);
	fb_preassign_bar(nic, 0, 0xfe000000u);
	fb_ports_attach(fb);

	ecam_result = AX_MCFG_E_RSDP;                 /* ECAM fails -> legacy fallback */
	CHECK_EQ(ax_pci_init(), 0);
	CHECK(has("pci: ECAM unavailable (-3: RSDP is malformed"));
	CHECK_EQ(strcmp(ax_pci_backend_name(), "legacy"), 0);
	CHECK(has("pci: backend legacy, 2 device(s)"));
	CHECK(has("pci 00:03.0 1af4:1042 class 010000"));
	CHECK(has("pci 00:03.0 bar0 mem32 base 00000000fe000000 size 1000"));
	f = ax_pci_find(0x1af4, 0x1042, 0);
	CHECK(f && f->bar[0].size == 0x1000 && f->bar[0].base == 0xfe000000u);   /* probed BARs visible via find */
	CHECK_EQ(fb_ports_bad(), 0);

	/* the case W09 hit on real q35: mapper not initialised -> E_MAP, must say why */
	logn = 0; logbuf[0] = 0;
	ecam_result = AX_MCFG_E_MAP;
	CHECK_EQ(ax_pci_init(), 0);
	CHECK(has("pci: ECAM unavailable (-2: could not map"));

	/* ECAM success: backend ecam, no port I/O used */
	logn = 0; logbuf[0] = 0;
	ecam_fb = fb; ecam_result = 1;
	unsigned ports_before = fb_ports_count();
	CHECK_EQ(ax_pci_init(), 0);
	CHECK_EQ(fb_ports_count(), ports_before);   /* ECAM path touched no legacy ports */
	CHECK(has("pci: backend ecam, 2 device(s)"));
	CHECK_EQ(strcmp(ax_pci_backend_name(), "ecam"), 0);
	CHECK(!has("ECAM unavailable"));
	CHECK(has("pci 00:03.0 bar0 mem32 base 00000000fe000000 size 1000"));

	/* W12 finding: ECAM "succeeds" (regions parsed) but reads nothing (map failure) -> legacy retry */
	logn = 0; logbuf[0] = 0;
	{
		struct fakebus *dead = fb_new();          /* ECAM view of an empty bus: all-ones */
		ecam_fb = dead; ecam_result = 1;
		CHECK_EQ(ax_pci_init(), 0);               /* legacy ports still see the real bus (fb) */
		CHECK(has("pci: ECAM enumerated 0 devices"));
		CHECK(has("pci: backend legacy, 2 device(s)"));
		CHECK_EQ(strcmp(ax_pci_backend_name(), "legacy"), 0);
		fb_free(dead);
	}

	/* empty bus: negative, logged, not fatal */
	logn = 0; logbuf[0] = 0;
	fb_free(fb);
	fb = fb_new();
	fb_ports_attach(fb);
	ecam_result = 0;                  /* zero regions counts as failure too */
	CHECK(ax_pci_init() < 0);
	CHECK(has("pci: ECAM unavailable (0: MCFG has no usable regions)"));
	CHECK(has("pci: backend legacy, 0 device(s)"));
	fb_free(fb);
	return FBT_END();
}
