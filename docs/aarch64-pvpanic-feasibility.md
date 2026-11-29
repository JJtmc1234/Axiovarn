<!-- SPDX-License-Identifier: MIT -->
# AArch64 guest: a nonzero QEMU exit through pvpanic-pci (T013 phase 2B, step 1 and 2)

Author L14-W08, 2026-11-29. Question from L14: can the AArch64 `virt` guest make QEMU exit nonzero, so a
failed boot test differs from PSCI SYSTEM_OFF (rc 0)? Evidence labels: **HOST** = run on this x86-64 host
without QEMU guest, **QEMU** = run under `qemu-system-aarch64` 11.1.2, TCG, `-display none`, with the exit
status measured. Nothing here ran on real hardware, with KVM, or with the MMU on.

## Answer in four lines
1. Yes. `-device pvpanic-pci -action panic=exit-failure` plus one byte store of `PVPANIC_PANICKED` (1) to BAR0
   makes QEMU exit **rc 1** (QEMU, measured, three runs). Without `-action panic=exit-failure` the same store
   exits **rc 0**, identical to PSCI SYSTEM_OFF: QEMU's default panic action is `shutdown` (QEMU `-help`).
2. Both flags pass `tests/boot/guard.py`; `-semihosting` is rejected (HOST, below).
3. The guest needs PCIe ECAM access, but only the minimum: find the device on bus 0, size and place BAR0, set
   the memory-enable bit, store one byte. About 75 lines of freestanding C (`kernel/arch/aarch64/pci_ecam.c`).
4. No simpler option that passes the guard gives a nonzero rc (QEMU table below). The only other way to tell a
   failure apart is the timeout (rc 124) the harness already uses.

## guard.py (HOST)
`python3 tests/boot/guard.py -- qemu-system-aarch64 -M virt -cpu cortex-a57 -m 128 -display none -nodefaults
-serial file:/dev/null -no-reboot <extra>`:

| extra | guard rc |
|---|---|
| (none) | 0 |
| `-device pvpanic-pci` | 0 |
| `-device pvpanic-pci -action panic=exit-failure` | 0 |
| `-device pvpanic-pci,events=1 -action panic=exit-failure` | 0 |
| `-action panic=exit-failure`, `-action shutdown=poweroff`, `-device pci-testdev` | 0 |
| `-semihosting` | 1: "semihosting lets the guest read/write host files" |
| `-semihosting-config enable=on,target=native` | 1: same reason |

So the classic semihosting `SYS_EXIT` with a nonzero code is not available.

## What the guest needs (QEMU, measured with the probe)
From the `virt` DTB (`-machine dumpdtb`, `dtc -I dtb`), node `pcie@10000000`, `compatible =
"pci-host-ecam-generic"`:
- `reg = <0x40 0x10000000 0 0x10000000>`: ECAM at **0x4010000000**, 256 MiB, `bus-range = <0 0xff>`.
- `ranges`: 32-bit MMIO **0x10000000, size 0x2eff0000** (type 0x2000000); 64-bit MMIO 0x8000000000 (size
  0x8000000000); I/O 0x3eff0000.
- Address above 4 GiB: fine with `-cpu cortex-a57` (40-bit PA), MMU off. Not tried with other CPUs.

Probe results: the pvpanic device is at 00:01.0 (ECAM offset 0x8000; slot 0 is the host bridge), ID 1b36:0011,
BAR0 is a 32-bit memory BAR of **16 bytes** (measured size 0x10), and it is **unassigned** at entry (no
firmware runs with `-kernel`), so the guest must place it. The probe put it at 0x10000000 and the byte store
there ended QEMU. Minimum code, in order:
1. ECAM address `base + (bus<<20 | dev<<15 | fn<<12 | reg)`; read vendor/device at reg 0 for dev 0..31.
2. Size BAR0 (write all-ones, read mask, restore), place it naturally aligned in the 32-bit MMIO window.
3. Command register |= 2 (memory space). Write only the low 16 bits back: the high half is write-1-to-clear status.
4. `*(volatile uint8_t *)bar0 = 1;`

Not needed: interrupts, MSI, bridge or bus-number programming (device is on the root bus), the other BARs.
Step 2's constants (ECAM base, window) are **hardcoded in the probe** from the measured DTB. A real driver must
read them from the DTB node. `kernel/arch/aarch64/fdt.c` does not do generic node lookup yet. A later step
could reuse T022's `kernel/drivers/pci` instead (ACPI MCFG based, needs `ax/mmio.h`): not tried.

## Exit codes (QEMU, `tests/aarch64/pvpanic_probe/run.sh`, all guarded, all headless)
| case | QEMU rc | note |
|---|---|---|
| PSCI SYSTEM_OFF | 0 | |
| PSCI SYSTEM_RESET with `-no-reboot` | **0** | not usable for failure |
| guest spins | 124 | `timeout 20` ended it |
| pvpanic store, default action | **0** | default is `-action panic=shutdown` |
| pvpanic store, `-action panic=exit-failure` | **1** | |
| same with `-device pvpanic-pci,events=1` | 1 | |
| same without `-no-reboot` | 1 | |
| pvpanic store, no `-no-reboot`, default action | 0 | |
| `-action panic=exit-failure` but no pvpanic device | 0 | guest found no device and powered off |

Other options from `-help` / `-device help` (no run): `-action` has no `exit-failure` for shutdown, reboot or
watchdog (values: shutdown, poweroff, pause, reset, inject-nmi, debug, none), so a watchdog (`sbsa-gwdt`,
`i6300esb`) cannot give a nonzero rc. The virt GPIO poweroff gives rc 0 (L14's measurement, not repeated).
`pci-testdev` and `iommu-testdev` exist but I did not look for an exit function.

## Cautions for the test harness
- Both flags must be in argv. With only the device, a panic is rc 0: a failing test would look like a pass.
  Check the argv before the run.
- rc 1 also means a QEMU startup error (for example a rejected DTB, seen in T041's n1b control). Print the
  `AXV-TEST FAIL ...` line on the serial console *before* the store so "guest said FAIL" can be told from
  "QEMU never ran the guest". The probe prints a line first and the log contained it in all pvpanic runs.
- If the guest cannot find the device it must not power off silently with rc 0. The probe does exactly that
  (last row), as a bring-up shortcut; a real test must report FAIL.
- Verdict rule stays: markers AND rc. rc 1 plus FAIL marker = guest-reported failure; rc 0 plus END marker =
  pass; anything else (124, 137, rc 1 without a FAIL marker) = harness failure.

## Step 2 (HOST + QEMU)
- `kernel/arch/aarch64/pci_ecam.{c,h}`: 75 + 36 lines, freestanding, callback based (ECAM offset in, 32-bit
  value out), so it runs on a real window and on a test buffer. Scope: bus 0, function 0, BAR0, memory BARs.
- HOST test `tests/host/a64_pci_ecam/run.sh`: fake config space is one exactly-sized 1 MiB heap buffer, ASan+UBSan:
  16 checks, pass=16 fail=0 skip=0. Covers offsets and rejects, find (slot 1, slot 31, wrong ID, empty), 32-bit
  16-byte BAR, unaligned window, 64-bit BAR in the high window, I/O BAR, zero-size BAR, window too small (BAR
  and command restored, status bit kept), 32-bit BAR above 4 GiB, unaligned `cfg`, NULL output.
  Four of my first expected values were wrong (not the code); the fake did not model write-1-to-clear status.
  Fixed in the test, the code did not change.
- Mutants (scratch, not committed): `+0x8000` on slot 31 read gave an ASan heap-buffer-overflow, 0 bytes after
  the 1 MiB region, exit 1; removing the BAR alignment turned `assign_window_unaligned` red (15/1).
- QEMU proof `tests/aarch64/pvpanic_probe/run.sh`: the table above; the script exits 0 only if every case gave
  the rc listed in it (an `as-measured` / `UNEXPECTED` verdict per row).
- Core dumps: `coredumpctl list --since -3min` after the sanitizer runs: "No coredumps found". The host test
  has the `prctl(PR_SET_DUMPABLE, 0)` constructor.
- Not covered: MMU on (ECAM and BAR need Device mappings), `highmem=off` (ECAM moves to a lower address; not
  measured), `-M virt,virtualization=on` (EL2, `smc` conduit), KVM, ACPI boot, a second BAR or a 64-bit pvpanic BAR.
