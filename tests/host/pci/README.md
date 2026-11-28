<!-- SPDX-License-Identifier: MIT -->
# tests/host/pci: MOCK PCI host tests (owner L01-W08)

Everything here runs against a software model of a PCI bus. It is **not hardware**; every test prints `MOCK`.

Run: `tests/host/pci/run.sh [test_name ...]` (builds with clang + ASan/UBSan, scratch in its own run dir under `~/.cache/axiovarn/host-tests/`, deleted on exit; set `AX_CACHE` to override).
Add a test: create `tests/host/pci/test_<x>.c` (or `fuzz.c`). It is picked up automatically. Put on one line:
`/* AXSRC: kernel/drivers/pci/pci_enum.c kernel/drivers/pci/pci_access.c */` for kernel sources it needs, and
`/* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */` for extra flags. `fakebus.c` and `fakebus_ports.c` are always linked.
Use `fbtest.h`: `FBT_BEGIN("name")`, `CHECK(c)`, `CHECK_EQ(a,b)`, `return FBT_END();`.

## Typical use
```c
struct fakebus *fb = fb_new();
fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
struct fb_dev *nic = fb_add_dev(fb, 0, 0, 3, 0, 0x1af4, 0x1042, 0x010000, 0);
fb_set_bar(nic, 0, FB_BAR_MEM64, 1 << 20, 0);       /* real sizing behaviour */
fb_add_msix(nic, 8, 1, 0x2000, 1, 0x3000);
fb_add_virtio_cap(nic, 1 /*common*/, 4, 0, 0x38);
struct ax_pci_ops ops = fb_ops(fb);                  /* ECAM view; fb_ops_legacy(fb) for 256 B view */
ax_pci_set_ops(&ops);
```
Model behaviour: absent device reads all-ones; Status has write-1-to-clear bits (0xF900); BAR low bits are
read-only and the address bits above the size are writable, so write-ones-read-back gives the size mask;
bridges route bus N only after software programs secondary/subordinate (`fb_set_routing(fb,0)` turns that off);
legacy view and non-PCIe devices cannot reach offsets >= 256 (read all-ones, writes dropped); misaligned or
oversize accesses count in `fb->bad_access`. Counters and an access log (`fb->reads_w[]`, `fb->writes_w[]`,
`fb_log_at`) let tests assert true-width access and no read-modify-write.
Malformed topologies: `fb_cap_set_next`, `fb_ext_cap_set_next`, `fb_poke` (backdoor, ignores masks), `fb_set_wmask`.

## Port I/O layer (`fakebus_ports.h`)
`fb_ports_attach(fb)` then `mock_inb/inw/inl/outb/outw/outl` emulate 0xCF8/0xCFC over the legacy view.
