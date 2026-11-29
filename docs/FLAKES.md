<!-- SPDX-License-Identifier: MIT -->
# Boot flakes (T037)

Status: MEASURED on 2026-11-29 for one ISO and one machine. Reproduce with the commands below.
This file is a dated log: add new measurements at the end, never overwrite old ones.

## The problem

UEFI boots under KVM (OVMF + Limine, `-machine q35`) occasionally stop before the kernel prints
its banner. The guest does not exit and does not halt; the harness reports TIMEOUT (exit 2), never a
pass. In every captured hang the vCPUs are running at CPL 0 in the firmware address range
(RIP 0x0ef5xxxx, for example `0xef57a03` and `0xef5782d`; with `-smp 4` all four vCPUs sit at
`0xef24a03`/`0xef2482d`), not in the kernel. BIOS (SeaBIOS) boots never showed it.

## The workaround under test

`tests/boot/run.sh` runs KVM guests with `-machine q35,accel=kvm,kernel_irqchip=split` by default
(`--irqchip default` or `AXV_IRQCHIP=default` restores QEMU's default). This is a WORKAROUND for an
unproven cause (hypothesis: a lost timer tick with KVM's in-kernel irqchip stalls an OVMF wait loop).
Nobody has shown the lost interrupt itself.

## Measurement 2026-11-29

- Tool: `tests/boot/flake_matrix.py` (strictly sequential, default and split runs interleaved
  per repeat), report by `tests/boot/flake_report.py` (Wilson 95% intervals).
- Case: `cases/boot-smoke.case` (banner only), per-run timeout 30 s, memory 256M.
- ISO: boot-suite test ISO built with `make test-iso` from main 9868dd62.
- Host: 48 CPUs, other agents running QEMU and builds at the same time, load average 15 to 18
  during the run (not an idle machine; load changes the hang rate, so only the interleaved
  comparison is fair).
- Commands:

      make defconfig && make test-iso
      AXV_ISO=build/test/axiovarn.iso python3 tests/boot/flake_matrix.py --firmware uefi --accel kvm \
          --smp 1,2,4 --ram 256M --irqchip default,split --repeats 30 --timeout 30
      AXV_ISO=build/test/axiovarn.iso python3 tests/boot/flake_matrix.py --firmware bios --accel kvm \
          --smp 1 --ram 256M --irqchip default,split --repeats 30 --timeout 30
      python3 tests/boot/flake_report.py <uefi results.jsonl> <bios results.jsonl>

### Result

UEFI, KVM, all smp values: default irqchip 5 timeouts in 90 runs (5.6%), split irqchip 0 in 90.
Per smp: 1 CPU 4/30 vs 0/30, 2 CPUs 0/30 vs 0/30, 4 CPUs 1/30 vs 0/30.
BIOS, KVM, 1 CPU: 0/30 default, 0/30 split. No run of any kind ended in FAIL or a harness error.

Fisher exact test for pooled UEFI 5/90 against 0/90: two-sided p about 0.06 (this run alone is
borderline). Together with W01's earlier interleaved runs on a different ISO (default 9/70, split
0/70, same method) the combined interleaved count is 14/160 against 0/160, p about 1e-4. That
supports the split setting avoiding the stall; it still does not identify the cause.

### Raw report (tests/boot/flake_report.py output)

Runs: 240 in 8 cell(s) from 2 file(s). Harness errors (0) are excluded from rates.

## Per cell

| Cell | n | Pass | Timeout | Fail | Harness error | Pass rate (Wilson 95%) |
|---|---|---|---|---|---|---|
| bios kvm smp=1 ram=256M irqchip=default | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| bios kvm smp=1 ram=256M irqchip=split | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| uefi kvm smp=1 ram=256M irqchip=default | 30 | 26 | 4 | 0 | 0 | 86.7% (70.3% to 94.7%) |
| uefi kvm smp=1 ram=256M irqchip=split | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| uefi kvm smp=2 ram=256M irqchip=default | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| uefi kvm smp=2 ram=256M irqchip=split | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| uefi kvm smp=4 ram=256M irqchip=default | 30 | 29 | 1 | 0 | 0 | 96.7% (83.3% to 99.4%) |
| uefi kvm smp=4 ram=256M irqchip=split | 30 | 30 | 0 | 0 | 0 | 100.0% (88.6% to 100.0%) |
| **All cells** | 240 | 235 | 5 | 0 | 0 | 97.9% (95.2% to 99.1%) |

## Default vs split irqchip

| Cell | default | split | split minus default | Intervals |
|---|---|---|---|---|
| bios kvm smp=1 ram=256M | 100.0% (88.6% to 100.0%) (n=30) | 100.0% (88.6% to 100.0%) (n=30) | +0.0 points | overlap: no demonstrated difference |
| uefi kvm smp=1 ram=256M | 86.7% (70.3% to 94.7%) (n=30) | 100.0% (88.6% to 100.0%) (n=30) | +13.3 points | overlap: no demonstrated difference |
| uefi kvm smp=2 ram=256M | 100.0% (88.6% to 100.0%) (n=30) | 100.0% (88.6% to 100.0%) (n=30) | +0.0 points | overlap: no demonstrated difference |
| uefi kvm smp=4 ram=256M | 96.7% (83.3% to 99.4%) (n=30) | 100.0% (88.6% to 100.0%) (n=30) | +3.3 points | overlap: no demonstrated difference |

Overlapping Wilson intervals mean this data cannot tell the two settings apart; it does not show that they are the same. Non-overlap is a strong hint, not a proof.

## Suspected firmware hangs

None.

## Failing runs

| Cell | Repeat | Outcome | Elapsed (s) | Note | Run dir |
|---|---|---|---|---|---|
| uefi kvm smp=1 ram=256M irqchip=default | 6 | timeout | 30.2 |  | `<cache>/L08/flake-final/uefi/runs/0012-uefi-kvm-smp1-256M-default-r6/run/20261129T004555-flake-1362155` |
| uefi kvm smp=1 ram=256M irqchip=default | 9 | timeout | 30.2 |  | `<cache>/L08/flake-final/uefi/runs/0017-uefi-kvm-smp1-256M-default-r9/run/20261129T004633-flake-1446478` |
| uefi kvm smp=1 ram=256M irqchip=default | 13 | timeout | 30.2 |  | `<cache>/L08/flake-final/uefi/runs/0025-uefi-kvm-smp1-256M-default-r13/run/20261129T004716-flake-1519946` |
| uefi kvm smp=1 ram=256M irqchip=default | 19 | timeout | 30.2 |  | `<cache>/L08/flake-final/uefi/runs/0037-uefi-kvm-smp1-256M-default-r19/run/20261129T004806-flake-1665554` |
| uefi kvm smp=4 ram=256M irqchip=default | 21 | timeout | 30.2 |  | `<cache>/L08/flake-final/uefi/runs/0161-uefi-kvm-smp4-256M-default-r21/run/20261129T005216-flake-1928845` |


## Caveats

- One ISO, one host, one day; the default-irqchip rate drifted between about 1% and 13% in earlier
  sessions with host load, so a single rate is not a constant.
- `-smp 2` showing 0/30 in the default arm is within noise at n=30 (the interval is 88.6% to 100%).
- Only the banner-only case was measured. `kernel-smoke-uefi` and `kernel-smp` use the same boot
  path but were not repeated 30 times here.
- Memory sizes other than 256M and TCG cells were not run in this measurement (not part of the
  suspected-hang pattern in earlier checks, but not measured here).
- The harness note `suspected_firmware_hang` did NOT fire for any of these five hangs: the rule
  needs a nearly empty serial log, and these hangs came after OVMF and Limine had printed text
  (the serial log ends in BdsDxe/Limine output). Treat the note as a subset; see the vCPU RIP in
  `regs.txt` of the kept failing run directories.

## History

| Date | Label | Cells | Default irqchip hangs | Split irqchip hangs |
|---|---|---|---|---|
| 2026-11-29 | main 9868dd62, boot-smoke, load 15 to 18 | uefi kvm smp 1,2,4 | 5/90 | 0/90 |
