/* SPDX-License-Identifier: MIT */
/* MOCK test: the ECAM backend (pci_mcfg.c + pci_ecam.c, L01-W03) against W08's fake PCI bus.
 * AXSRC: kernel/drivers/pci/pci_mcfg.c kernel/drivers/pci/pci_ecam.c
 *
 * The fake bus is a register model, not memory, so it cannot be mapped as ECAM. Instead the test
 * SNAPSHOTS the fake bus through its own ECAM-view ops (fb_ops) into a plain buffer laid out as real
 * ECAM, hands that buffer out as the "MMIO" for ax_mmio_map, and checks that our backend returns
 * exactly what the fake bus returns, at every width, for every bus/dev/fn/offset. That proves the
 * address math, bus-range handling and width handling on a multi-bus topology (bridge, multifunction,
 * PCIe extended space, absent devices). ACPI tables are hand-built (MOCK). Write semantics (W1C etc.)
 * belong to the fake bus and are not exercised here; see tests/host/pci_ecam for write placement. */
#include <stdlib.h>
#include <string.h>
#include "fbtest.h"
#include "fakebus.h"
#include "../../../kernel/drivers/pci/pci_ecam.h"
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
static u64 build_tables(u8 start_bus, u8 end_bus)
{
	memset(arena, 0, sizeof arena);
	u8 *m = arena + 0x400; u8 *x = arena + 0x100;
	memcpy(m, "MCFG", 4); put32(m + 4, 44 + 16); m[8] = 1;
	put32(m + 44, (u32)ECAM_PHYS); put32(m + 48, (u32)(ECAM_PHYS >> 32)); m[52] = 0; m[53] = 0; m[54] = start_bus; m[55] = end_bus;
	fixsum(m, 60, 9);
	memcpy(x, "XSDT", 4); put32(x + 4, 44); x[8] = 1; put32(x + 36, ARENA_BASE + 0x400); fixsum(x, 44, 9);
	u8 *r = arena;
	memcpy(r, "RSD PTR ", 8); r[15] = 2; put32(r + 20, 36); put32(r + 24, ARENA_BASE + 0x100); fixsum(r, 20, 8); fixsum(r, 36, 32);
	return ARENA_BASE;
}

static struct fakebus *topology(void)
{
	struct fakebus *fb = fb_new();
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_bridge(fb, 0, 0, 0x1c, 0, 0x8086, 0x3420, 1, 2, 1);            /* 00:1c.0 -> buses 1..2 */
	struct fb_dev *nic = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 1);
	fb_set_multifunction(nic);
	fb_add_dev(fb, 0, 0, 3, 1, 0x1af4, 0x1043, 0x020000, 1);
	fb_add_dev(fb, 0, 0, 3, 7, 0x1af4, 0x1044, 0x020000, 1);
	struct fb_dev *e = fb_add_dev(fb, 0, 1, 0, 0, 0x10ec, 0x8168, 0x020000, 2);
	fb_set_pcie(e); fb_add_ext_cap(e, 0x0001, 1, 0x48);
	fb_add_dev(fb, 0, 2, 31, 7, 0xAAAA, 0xBBBB, 0x0c0330, 3);             /* far corner of bus 2 */
	fb_add_dev(fb, 0, 3, 5, 2, 0xCCCC, 0xDDDD, 0x010000, 0);              /* bus 3: behind no bridge (unrouted) */
	return fb;
}

int main(void)
{
	FBT_BEGIN("ECAM backend vs fake bus (pci_mcfg.c, pci_ecam.c)");
	ecam_buf = calloc(NBUS, 1 << 20);
	struct fakebus *fb = topology();
	struct ax_pci_ops fbo = fb_ops(fb);

	/* snapshot the fake bus into ECAM layout */
	for (int b = 0; b < NBUS; b++) for (int d = 0; d < 32; d++) for (int f = 0; f < 8; f++) {
		struct ax_pci_addr a = { 0, b, d, f };
		for (int off = 0; off < 4096; off += 4) {
			u32 v = fbo.read(fbo.ctx, a, off, 4);
			put32(ecam_buf + (((u64)b << 20) | ((u64)d << 15) | ((u64)f << 12) | (u64)off), v);   /* independent of the code under test */
		}
	}

	struct ax_pci_ops ops;
	u64 rsdp = build_tables(0, NBUS - 1);
	CHECK_EQ(ax_pci_ecam_init_rsdp(rsdp, &ops), 1);

	unsigned bad = 0, present = 0, nread = 0;
	for (int b = 0; b < NBUS; b++) for (int d = 0; d < 32; d++) for (int f = 0; f < 8; f++) {
		struct ax_pci_addr a = { 0, b, d, f };
		int here = (fbo.read(fbo.ctx, a, 0, 4) != 0xFFFFFFFFu);
		present += here;
		for (int off = 0; off < 4096; off += (here ? 1 : 64)) {
			for (int w = 1; w <= 4; w <<= 1) {
				if (off & (w - 1)) continue;
				nread++;
				if (ops.read(ops.ctx, a, off, w) != fbo.read(fbo.ctx, a, off, w)) bad++;
			}
		}
	}
	printf("  compared %u reads over %u present functions\n", nread, present);
	CHECK_EQ(bad, 0);
	CHECK_EQ(present, 7);       /* host, bridge, nic x3, e1000-like on bus1, bus2 corner (bus3 unrouted) */
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 0, 0, 0}, 0, 4), 0x29c08086u);
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 1, 0, 0}, 0, 2), 0x10ecu);
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 2, 31, 7}, 2, 2), 0xBBBBu);
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 1, 0, 0}, 0x100, 4) & 0xffff, 0x0001u);   /* ext cap header */
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 3, 5, 2}, 0, 4), 0xFFFFFFFFu);            /* unrouted */

	/* a window that covers only buses 1..2: bus 0 and 3 must not be reachable through our backend */
	ax_pci_ecam_shutdown();
	rsdp = build_tables(1, 2);
	CHECK_EQ(ax_pci_ecam_init_rsdp(rsdp, &ops), 1);
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 1, 0, 0}, 0, 2), 0x10ecu);
	CHECK_EQ(ops.read(ops.ctx, (struct ax_pci_addr){0, 0, 0, 0}, 0, 4), 0xFFFFFFFFu);
	ax_pci_ecam_shutdown();

	/* TODO(W04): once pci_enum.c lands, run ax_pci_enumerate over fb_ops and over this backend and compare. */
	free(ecam_buf);
	fb_free(fb);
	return FBT_END();
}
