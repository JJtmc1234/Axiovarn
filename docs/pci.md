<!-- SPDX-License-Identifier: MIT -->
# PCI / PCIe

Status: x86-64 only. Everything below was read in the code on `main` at aed7ec63 and the tests were run
against that tree. Where something is not implemented it says so. If code and this file disagree, the
code wins and this file is the bug.

## 1. License
- Kernel code (`kernel/drivers/pci/`, `kernel/include/ax/pci.h`, `pci_ids.h`, `io.h`): **GPL-3.0-only**.
- Tests and scripts (`tests/host/pci/`, `tests/host/pci_ecam/`, `tests/host/io/`, `tests/boot/pci-q35-run.sh`,
  `tests/boot/pci/`): **MIT**.
- Every file in those directories carries an `SPDX-License-Identifier` line, and every new file must.
- The draft syscall exception is not adopted. No SPDX line may mention it (see `docs/LICENSING.md`).

## 2. Architecture

```
driver (virtio-blk, ...)
   |  ax_pci_find / ax_pci_enable / ax_pci_find_cap / ax_pci_map_bar / readl / writel
pci_init.c    ax_pci_init(): choose backend, enumerate, probe BARs, log (called once by kmain)
pci_enum.c    bus walk, bridges, multifunction -> static table of AX_PCI_MAX_DEVS (64) devices
pci_bar.c     BAR probe, window assign, ROM probe, ax_pci_map_bar -> ax_mmio_map()
pci_cap.c     capability and extended capability walk, MSI/MSI-X info, vendor (virtio) caps
pci_access.c  ops registry, width helpers, ax_pci_enable / ax_pci_disable
   |  struct ax_pci_ops { read, write, ctx }
   +-- pci_legacy.c            I/O ports 0xCF8/0xCFC, offsets 0..255, segment 0
   +-- pci_ecam.c, pci_mcfg.c  memory-mapped config via ACPI MCFG, offsets 0..4095
io.h  readb..readq, writeb..writeq, ax_io_wmb, ax_io_rmb
```

### 2.1 Backends
`read(ctx, addr, off, width)` and `write(ctx, addr, off, width, val)`, width 1, 2 or 4, true width, no
read-modify-write (the Status register at 0x06 has write-1-to-clear bits). An absent device reads all-ones.
With no backend registered, reads return all-ones and writes are dropped.

- **Legacy**: address to 0xCF8, data through `0xCFC + (off & 3)` with `outb/outw/outl`. Offsets 0..255 only,
  so extended capabilities are invisible.
- **ECAM**: `pci_mcfg.c` finds MCFG from the RSDP the bootloader gave (`ax_boot_info()->rsdp_phys`) through
  the XSDT or RSDT with signature, checksum, length and bounds checks. `pci_ecam.c` maps each bus lazily with
  `ax_mmio_map`. A failed per-bus map logs `ecam: ax_mmio_map failed ...` and that bus reads as all-ones.

### 2.2 ECAM base convention and the 2^52 rule
The MCFG base address is the address that **bus 0 of the segment would have**, not the address of
`start_bus`. The offset of a function is `bus << 20 | dev << 15 | fn << 12 | off`, and `start_bus` does not
enter the math. This lives in one place, `pci_ecam.h`, which quotes the Linux source it follows
(`arch/x86/pci/mmconfig_64.c`). The header states that it was not checked against the PCI Firmware
specification text. On q35 `start_bus` is 0, so QEMU cannot distinguish the two readings; only the host test
with `start_bus=1` covers it.

MCFG entries are rejected (logged as `mcfg: skip ...`) when:
- `start_bus > end_bus`, the base is 0, or the base is not 1 MiB aligned;
- the base is at or above 2^52, or `base + ((end_bus + 1) << 20)` is above 2^52 (checked base first, so
  no 64-bit wrap is possible; a base near 2^64 once wrapped and made bus 1 map physical address 0);
- the entry overlaps an already accepted region of the same segment, or the region table is full.

## 3. Bring-up: `ax_pci_init()`
`kmain` calls it once, after `arch_init()`. It never halts: failures log and return a negative value.

**Prerequisite:** `ax_mm_early_init()` must have run before `ax_pci_init()`. ECAM needs
`ax_phys_map_ro()` (to read ACPI tables) and `ax_mmio_map()`, and both fail until the T005 mapper is
initialised. If it has not run, ECAM fails with `AX_MCFG_E_MAP` and `ax_pci_init()` **silently falls back to
legacy** (the boot still works, but extended capabilities are lost). On `main`, `arch_init()` calls
`ax_mm_early_init()` when `AX_ARCH_ENABLE_MM` is on, which is the default. Building with
`-DAX_ARCH_ENABLE_MM=0` therefore means legacy PCI. `ax_pci_backend_name()` returns `"ecam"`, `"legacy"` or
`"none"`.

Log lines (from `pci_init.c`, `pci_ecam.c`, `pci_enum.c`):

```
ecam: seg 0 buses 0-255 base e0000000        one per accepted MCFG region (q35 values)
pci: backend ecam, 6 device(s)
pci: ECAM unavailable (<code>: <reason>), using legacy
pci: ECAM enumerated 0 devices (<n> region(s) parsed; check MMIO mapper and MCFG bus range), using legacy
pci: backend legacy, <n> device(s)
pci BB:DD.F vvvv:dddd class cccccc           one per device, from pci_enum.c
pci BB:DD.F bar<k> <io|mem32|mem64> base <16 hex> size <hex>[ pf]
pci BB:DD.F BAR probe failed
pci: table full (64), <n> devices dropped
```
`<reason>` is one of: `MCFG has no usable regions`, `no RSDP from the bootloader`, `could not map an ACPI
table or ECAM bus (is the MMIO mapper initialised?)`, `RSDP is malformed (signature, checksum or length)`,
`no usable XSDT/RSDT`, `no valid MCFG table`, `unknown error`. Return value: 0 ok, -1 empty bus, -2 if any
BAR probe failed.

## 4. API summary
- **Config access**: `ax_pci_read8/16/32(addr, off)`, `ax_pci_write8/16/32(addr, off, v)`, `ax_pci_set_ops`.
- **Enumeration**: `ax_pci_enumerate(out, max)`, `ax_pci_find(vendor, device, nth)`,
  `ax_pci_find_class(class, mask, nth)` (class is `class<<16 | subclass<<8 | prog_if`). The table stores
  `header_type` with the multifunction bit (0x80) masked off. Bridges are followed with bounded depth; bad or
  repeated bus numbers are logged and not followed.
- **Command register**: `ax_pci_enable(d, bits)` and `ax_pci_disable(d, bits)`. They read and write only the
  16-bit Command register at 0x04 (a 32-bit write there would also write Status). `bits` must be a non-empty
  subset of `AX_PCI_CMD_IO | AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER`. **INTx Disable (bit 10) is deliberately
  excluded** until MSI/MSI-X programming is a scoped task; passing it returns -1. The write is skipped if
  nothing changes. It reads back, and returns 0 on success, -1 for bad bits, an absent device (Command reads
  0xFFFF) or a read-back mismatch.
- **BARs**: `ax_pci_probe_bars` (write all-ones and restore, decode disabled, IO/MEM32/MEM64, prefetchable,
  size 0 = unimplemented), `ax_pci_probe_rom`, `ax_pci_assign_bars(d, window)`, `ax_pci_map_bar(d, bar)`
  (uncached pointer through `ax_mmio_map`; NULL for unimplemented, I/O, unassigned or failed).
- **Capabilities**: `ax_pci_find_cap` (0 if none; chain stops on a revisit, a pointer below 0x40, or 48
  steps), `ax_pci_find_ext_cap` (needs ECAM and a PCIe cap), `ax_pci_msi_info`, `ax_pci_msix_info`
  (0 ok, negative if absent or malformed, output written only on success),
  `ax_pci_next_vendor_cap(d, prev, &off)` (`prev = 0` starts, returns 1 found and 0 at the end, a `prev` not on
  the chain ends instead of restarting), `ax_pci_virtio_cap(d, cap_off, &out)`.
- **MMIO**: `ax/io.h` provides `readb/w/l/q`, `writeb/w/l/q` (volatile, compiler barriers, no CPU fence for
  UC mappings), `ax_io_wmb()` (`sfence`) and `ax_io_rmb()` (`lfence`) for WC or non-temporal stores.

## 5. Driver example: virtio-blk (illustrative, not compiled)
Modern virtio-blk is 1af4:1042. QEMU's default virtio-blk-pci is the transitional 1af4:1001 (I/O BAR0, MEM
BARs); the legacy register layout is not covered here.

```c
const struct ax_pci_dev *d = ax_pci_find(0x1af4, 0x1042, 0);
if (!d) return -1;
if (ax_pci_enable(d, AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER) < 0) return -1;

void *common = 0, *notify = 0, *devcfg = 0;
u32 mult = 0;
u16 off = 0;
while (ax_pci_next_vendor_cap(d, off, &off)) {        /* 1 = found, 0 = end */
    struct ax_pci_virtio_cap c;
    if (ax_pci_virtio_cap(d, off, &c) < 0) continue;  /* malformed cap: skip */
    u8 *base = ax_pci_map_bar(d, c.bar);              /* real code maps each BAR once */
    if (!base) return -1;
    if (c.cfg_type == 1) common = base + c.offset;
    if (c.cfg_type == 2) { notify = base + c.offset; mult = c.notify_mult; }
    if (c.cfg_type == 4) devcfg = base + c.offset;
}
/* Then: reset via device_status, negotiate features, set up queues with readl/writel,
   ax_io_wmb() before the notify write. Virtqueue code is not part of the PCI layer. */
```

## 6. Limits
- Static table of 64 devices; extra devices are dropped and logged (`pci: table full`).
- No hotplug. One enumeration at boot (calling `ax_pci_init()` again re-enumerates).
- No MSI/MSI-X programming and no INTx masking. Only the `msi_info`/`msix_info` readers exist.
- Legacy backend: segment 0, offsets 0..255. ECAM needs the T005 mapper (section 3).
- Fixed tables, no allocator. x86-64 only.

## 7. TEST STATUS

Two kinds, never mixed:
- **MOCK**: host tests against a software PCI bus (`tests/host/pci/fakebus*`) or plain memory. They check
  logic. They say nothing about real hardware or QEMU.
- **QEMU**: the real kernel booted headless (`-display none`, q35, UEFI) with the serial log parsed.

Verified by L01-W11 on 2026-11-28, tree of `main` aed7ec63, by running the commands in the last column.

### MOCK (host)
| Area | Test | Result |
|---|---|---|
| Fake bus model | `test_fakebus`, `test_fakebus_selfcheck` | PASS |
| Legacy backend | `test_legacy` | PASS |
| Enumeration (multifunction, bridges, loops, depth, 64-device cap) | `test_enum`, `test_enum_backends` | PASS |
| BAR probe, assign, rollback | `test_bar`, `test_bar_fakebus`, `test_w12_bar_rollback` | PASS |
| Capabilities | `test_cap` | PASS |
| `ax_pci_enable` / `ax_pci_disable` | `test_enable` | PASS |
| `ax_pci_init` backend choice and fallback | `test_init` | PASS |
| ECAM on the fake bus and init | `test_ecam_fakebus`, `test_ecam_init` | PASS |
| Config-space fuzzer | `fuzz` | PASS (bounded, seeded) |
| MCFG parse and ECAM math, hand-built tables, including `start_bus=1` and the 2^52 rule | `tests/host/pci_ecam/run.sh` | 148 checks, 0 failed |
| MMIO accessors (plain buffer plus generated-assembly checks) | `tests/host/io/run.sh` | PASS |

Run: `tests/host/pci/run.sh` (14 of 14 passed), `tests/host/pci_ecam/run.sh`, `tests/host/io/run.sh`.

### QEMU (real boots)
| Run | Command | Result |
|---|---|---|
| With a virtio-blk | `tests/boot/pci-q35-run.sh build/test/axiovarn.iso` | `pci: backend ecam, 6 device(s)`, `AXV-TEST END pci pass=17 fail=0 skip=0`, QEMU exit 33 |
| Without a virtio-blk | `tests/boot/run.sh --iso build/test/axiovarn.iso --debug-exit --memory 512M --smp 1 --firmware uefi` | `pci: backend ecam, 5 device(s)`, `AXV-TEST END pci pass=7 fail=0 skip=7`, QEMU exit 33 |

What the real boots show: ECAM was the backend actually used (`ecam: seg 0 buses 0-255 base e0000000` and
`pci.backend_ecam` passes). Devices found with the virtio-blk: host bridge 8086:29c0 at 00:00.0, VGA
1234:1111 at 00:01.0, virtio-blk 1af4:1001 at 00:02.0, ICH9 LPC 8086:2918 at 00:1f.0, SATA 8086:2922 at
00:1f.2, SMBus 8086:2930 at 00:1f.3 (checked by `pci.q35_device_table_exact`). The virtio-blk checks cover
BAR0 I/O 0x80, BAR4 64-bit prefetchable, MSI-X and a vendor capability. The no-device run skips the 7 checks
that need the virtio-blk, each with a reason, and the other 7 pass. A skip is not a pass:
`pci-q35-run.sh` fails unless the log has `pci: virtio-blk present` and `fail=0 skip=0`.

Not covered by any test: the legacy-fallback path on a real boot on `main` (it was exercised on a pre-merge
branch by L01-W09 with the mapper not initialised, and by `test_init` as MOCK), the ECAM
`start_bus > 0` case on real hardware, extended capability walking on a real device, MSI/MSI-X
programming (not implemented), hotplug (not implemented), and any hardware other than QEMU q35.

### How to run the boots
```
make defconfig        # fresh tree only; without it make test-iso stops on a missing ax/autoconf.h
make test-iso         # builds build/test/axiovarn.iso with -DAX_BOOT_TEST
tests/boot/pci-q35-run.sh build/test/axiovarn.iso
```
`tests/boot/pci-q35-run.sh` takes memory, smp, firmware and timeout from `tests/boot/pci/pci-q35.case.manual`,
attaches a 1 MiB file-backed virtio-blk with `snapshot=on` (the image is never written), keeps its scratch in a
private directory under the host-tests cache and deletes it afterwards. The case file is `.manual` and not
in `tests/boot/cases/` because `make test` boots every `cases/*.case` without extra QEMU arguments, so the
virtio-blk would be missing and its checks would skip. It moves back to `tests/boot/cases/pci-q35.case`
when L08's harness gains a key for extra QEMU arguments.
