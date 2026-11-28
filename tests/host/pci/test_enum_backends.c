// SPDX-License-Identifier: MIT
/* MOCK test: ax_pci_enumerate (W04's real code) over FOUR views of the SAME fake bus (W08), all must give the same device table:
 *   A  fb_ops_legacy(fb)         the fake bus's 256-byte view, direct
 *   B  fb_ops(fb)                the fake bus's ECAM view, direct
 *   C  real pci_mcfg.c + pci_ecam.c backend (L01-W03) over an ECAM-layout snapshot of the fake bus (hand-built RSDP/XSDT/MCFG)
 *   D  real pci_legacy.c backend (0xCF8/0xCFC) over the fake bus's port layer
 * The fake bus is a model, not hardware; the snapshot for C is plain memory (no W1C etc.), which is fine because enumeration only reads.
 * Enumeration must never write config space: checked on A, B, D through the fake bus counters and on C by comparing the buffer afterwards.
 * AXSRC: kernel/drivers/pci/pci_mcfg.c kernel/drivers/pci/pci_ecam.c kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_access.c kernel/drivers/pci/pci_legacy.c
 * AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
#include <stdlib.h>
#include <string.h>
#include "fbtest.h"
#include "fakebus.h"
#include "fakebus_ports.h"
#include "../../../kernel/drivers/pci/pci_ecam.h"
#include "../../../kernel/drivers/pci/pci_legacy.h"
#include <ax/boot.h>
#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>
static void ax_crash_exit(int sig) { (void)sig; _exit(99); }   /* a crash exits, it never dumps */
__attribute__((constructor)) static void ax_nodump(void)
{
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL };
	for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
		signal(sigs[i], ax_crash_exit);
}

#define NBUS 8
#define ECAM_PHYS 0xE0000000ull
#define ARENA_BASE 0x100000ull
static u8 arena[0x2000];
static u8 *ecam_buf;

const void *ax_phys_map_ro(uint64_t phys, size_t len)
{
	if (phys < ARENA_BASE || !len || phys + len > ARENA_BASE + sizeof arena) return NULL;
	return arena + (phys - ARENA_BASE);
}
void ax_phys_unmap_ro(const void *v, size_t l) { (void)v; (void)l; }
void *ax_mmio_map(uint64_t phys, size_t len)
{
	if (phys < ECAM_PHYS || phys + len > ECAM_PHYS + ((u64)NBUS << 20)) return NULL;
	return ecam_buf + (phys - ECAM_PHYS);
}
void ax_mmio_unmap(void *v, size_t l) { (void)v; (void)l; }
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
void printk(const char *f, ...) { (void)f; }

static void put32(u8 *p, u32 v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static void fixsum(u8 *t, u32 len, int at) { u8 s = 0; t[at] = 0; for (u32 i = 0; i < len; i++) s += t[i]; t[at] = -s; }
static u64 build_tables(void)
{
	memset(arena, 0, sizeof arena);
	u8 *m = arena + 0x400, *x = arena + 0x100, *r = arena;
	memcpy(m, "MCFG", 4); put32(m + 4, 60); m[8] = 1;
	put32(m + 44, (u32)ECAM_PHYS); put32(m + 48, (u32)(ECAM_PHYS >> 32)); m[54] = 0; m[55] = NBUS - 1;
	fixsum(m, 60, 9);
	memcpy(x, "XSDT", 4); put32(x + 4, 44); x[8] = 1; put32(x + 36, ARENA_BASE + 0x400); fixsum(x, 44, 9);
	memcpy(r, "RSD PTR ", 8); r[15] = 2; put32(r + 20, 36); put32(r + 24, ARENA_BASE + 0x100); fixsum(r, 20, 8); fixsum(r, 36, 32);
	return ARENA_BASE;
}

static struct fakebus *topology(void)
{
	struct fakebus *fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	struct fb_dev *nic = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 1);
	fb_set_multifunction(nic); fb_set_subsys(nic, 0x1af4, 0x0002); fb_set_irq(nic, 11, 1);
	fb_add_dev(fb, 0, 0, 3, 1, 0x1af4, 0x1043, 0x020000, 1);
	fb_add_dev(fb, 0, 0, 3, 7, 0x1af4, 0x1044, 0x030000, 2);
	fb_add_bridge(fb, 0, 0, 0x1c, 0, 0x8086, 0x3420, 1, 3, 1);           /* 00:1c.0 -> 1..3 */
	fb_add_bridge(fb, 0, 1, 0, 0, 0x1b36, 0x000c, 2, 3, 1);              /* 01:00.0 -> 2..3, nested */
	fb_add_bridge(fb, 0, 2, 0, 0, 0x1b36, 0x000c, 3, 3, 1);              /* 02:00.0 -> 3 */
	struct fb_dev *e = fb_add_dev(fb, 0, 3, 0, 0, 0x10ec, 0x8168, 0x020000, 5);
	fb_set_pcie(e); fb_add_ext_cap(e, 0x0001, 1, 0x48);
	struct fb_dev *c0 = fb_add_dev(fb, 0, 1, 31, 0, 0xAAAA, 0xB000, 0x0c0330, 3);   /* far corner of bus 1: dev 31, multifunction */
	fb_set_multifunction(c0);
	fb_add_dev(fb, 0, 1, 31, 7, 0xAAAA, 0xBBBB, 0x0c0330, 3);                       /* ... fn 7 */
	fb_add_dev(fb, 0, 1, 30, 7, 0xAAAA, 0xBBBC, 0x0c0330, 3);                       /* fn 7 with NO fn 0: not discoverable by the PCI rules */
	fb_add_dev(fb, 0, 5, 5, 2, 0xCCCC, 0xDDDD, 0x010000, 0);             /* bus 5: no bridge leads there */
	return fb;
}

#define MAXD 64
struct snap { int n; struct ax_pci_dev d[MAXD]; };
static void take(struct snap *s) { s->n = ax_pci_enumerate(s->d, MAXD); }

static int same(const struct ax_pci_dev *a, const struct ax_pci_dev *b)
{
	return a->addr.seg == b->addr.seg && a->addr.bus == b->addr.bus && a->addr.dev == b->addr.dev && a->addr.fn == b->addr.fn &&
	       a->vendor == b->vendor && a->device == b->device && a->class_code == b->class_code && a->revision == b->revision &&
	       a->header_type == b->header_type && a->secondary_bus == b->secondary_bus && a->irq_line == b->irq_line &&
	       a->irq_pin == b->irq_pin && a->subsys_vendor == b->subsys_vendor && a->subsys_device == b->subsys_device;
}
static void compare(const char *name, const struct snap *ref, const struct snap *got)
{
	int bad = 0;
	if (ref->n != got->n) { bad = 1; printf("  %s: count %d vs reference %d\n", name, got->n, ref->n); }
	for (int i = 0; i < ref->n && i < got->n; i++)
		if (!same(&ref->d[i], &got->d[i])) {
			bad++;
			printf("  %s: device %d differs: %02x:%02x.%x %04x:%04x vs %02x:%02x.%x %04x:%04x\n", name, i,
			       got->d[i].addr.bus, got->d[i].addr.dev, got->d[i].addr.fn, got->d[i].vendor, got->d[i].device,
			       ref->d[i].addr.bus, ref->d[i].addr.dev, ref->d[i].addr.fn, ref->d[i].vendor, ref->d[i].device);
		}
	CHECK_EQ(bad, 0);
}

int main(void)
{
	FBT_BEGIN("enumeration through four backends of one fake bus (ECAM backend by L01-W03, enum by W04)");
	ecam_buf = calloc(NBUS, 1 << 20);
	struct fakebus *fb = topology();
	struct snap A, B, C, D;

	/* A: fake bus legacy view */
	struct ax_pci_ops lo = fb_ops_legacy(fb);
	ax_pci_set_ops(&lo); fb_stats_reset(fb); take(&A);
	CHECK_EQ(fb->writes, 0);
	CHECK_EQ(fb->bad_access, 0);

	/* independent expectation (not derived from any backend): host, nic fn0/1/7, bridge, 2 nested bridges, endpoint, 01:1f.0 and 01:1f.7 = 10;
	 * 01:1e.7 has no function 0, so the multifunction rule hides it; bus 5 is unreachable. */
	CHECK_EQ(A.n, 10);
	int have_unrouted = 0, have_nested = 0, have_fn7 = 0;
	for (int i = 0; i < A.n; i++) {
		if (A.d[i].vendor == 0xCCCC) have_unrouted = 1;
		if (A.d[i].vendor == 0x1b36 && A.d[i].addr.bus == 2) have_nested = (A.d[i].secondary_bus == 3);
		if (A.d[i].addr.bus == 0 && A.d[i].addr.dev == 3 && A.d[i].addr.fn == 7) have_fn7 = 1;
	}
	CHECK(!have_unrouted);                 /* bus 5 is unreachable */
	CHECK(have_nested);                    /* 02:00.0 bridge followed with secondary 3 */
	CHECK(have_fn7);                       /* multifunction fn7 found */
	int hid = 0, c31 = 0;
	for (int i = 0; i < A.n; i++) { if (A.d[i].vendor == 0xAAAA && A.d[i].addr.dev == 30) hid = 1; if (A.d[i].vendor == 0xAAAA && A.d[i].addr.dev == 31) c31++; }
	CHECK(!hid);                           /* fn7 without fn0 is not enumerated */
	CHECK_EQ(c31, 2);                      /* dev 31 fn0 and fn7 both found: the ECAM dev<<15 field at its top value */

	/* B: fake bus ECAM view */
	struct ax_pci_ops eo = fb_ops(fb);
	ax_pci_set_ops(&eo); fb_stats_reset(fb); take(&B);
	CHECK_EQ(fb->writes, 0);
	compare("B fb ECAM view", &A, &B);

	/* C: real ECAM backend over a snapshot of the fake bus */
	for (int b = 0; b < NBUS; b++) for (int d = 0; d < 32; d++) for (int f = 0; f < 8; f++) {
		struct ax_pci_addr a = { 0, b, d, f };
		for (int off = 0; off < 4096; off += 4)
			put32(ecam_buf + (((u64)b << 20) | ((u64)d << 15) | ((u64)f << 12) | (u64)off), eo.read(eo.ctx, a, off, 4));
	}
	u8 *before = malloc((size_t)NBUS << 20); memcpy(before, ecam_buf, (size_t)NBUS << 20);
	struct ax_pci_ops co;
	CHECK_EQ(ax_pci_ecam_init_rsdp(build_tables(), &co), 1);
	ax_pci_set_ops(&co); take(&C);
	compare("C real ECAM backend", &A, &C);
	CHECK(memcmp(before, ecam_buf, (size_t)NBUS << 20) == 0);     /* enumeration wrote nothing */
	free(before);

	/* D: real legacy backend over the fake bus ports */
	fb_ports_attach(fb);
	ax_pci_legacy_register(); fb_stats_reset(fb); take(&D);
	CHECK_EQ(fb->writes, 0);
	compare("D real legacy backend", &A, &D);

	/* the same enumeration twice over one backend is stable (static tables are reset) */
	struct snap D2; take(&D2); compare("D second run", &D, &D2);

	/* removing a device is seen identically by every backend */
	struct fb_dev *gone = fb_find(fb, 0, 0, 3, 1);
	fb_remove(fb, gone);
	take(&D2);
	CHECK_EQ(D2.n, 9);
	ax_pci_set_ops(&lo); take(&A); CHECK_EQ(A.n, 9);
	compare("D after removal vs A", &A, &D2);

	ax_pci_ecam_shutdown();
	free(ecam_buf);
	fb_free(fb);
	return FBT_END();
}
