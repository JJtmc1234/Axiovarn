<!-- SPDX-License-Identifier: MIT -->
# T034 F1: make the HHDM non-executable

Worker L04-W03, 2026-11-28. Base main a1851973. This branch holds only the fix (`kernel/mm/hhdm_nx.c`,
`kernel/include/ax/hhdm_nx.h`, one call in `kernel/arch/x86_64/arch_init.c`) and this note. The audit harness that
measures it (`-DAX_WX_AUDIT=1`, branch `agent/L04-W03-wxaudit`, commit 32a6f18a / c997986b) is a separate merge decision.

IMPORTANT about the numbers: the wxaudit before/after counts (35/11 -> 39/7) were measured on the STACKED tree
(audit commit c997986b, then the fix 2418e26b, branch `agent/L04-W03-f1-hhdm-nx`), not on this branch, which has no
audit code. The default-boot, boot-suite and build checks for THIS branch are in the last section.

## T034 F1: HHDM made non-executable

Change: `kernel/mm/hhdm_nx.c` (`ax_hhdm_enforce_nx`), one call in `kernel/arch/x86_64/arch_init.c` right after
`ax_paging_init`. It walks the live tables from CR3 and sets XD (bit 63) in place on each present leaf (4 KiB, 2 MiB,
1 GiB) whose address is in `[hhdm_offset, AX_MMIO_BASE)`. No page is split (XD is per leaf, a large page just becomes NX
as a whole), intermediate entries are untouched, CR0.WP is unchanged, then the local TLB is flushed. It refuses to run
if EFER.NXE is off (XD would then cause a reserved-bit #PF). The kernel image, MMIO region and kstack arena live in other
PML4 slots and are not touched. The kernel half is shared by all address spaces through common PDPTs, so the change
reaches every space. Boot log gains one line: `arch: HHDM made non-executable (2621 leaves changed, 0 already NX)`.

Nothing legitimately executes through the HHDM: the kernel runs from its own mapping at `AX_KIMAGE_BASE`, user code is
mapped by `ax_map*`, and there is no AP trampoline or JIT in the tree (`rg trampoline|jit` finds only comments).

Evidence (fresh baseline = main a1851973; F1 = 2418e26b; QEMU q35, 256M, 1 CPU, UEFI; KVM `-cpu host` and TCG `-cpu max`):

| Check | main a1851973 | F1 | Same on KVM and TCG |
|---|---|---|---|
| default boot log (UEFI, 25 s) | reference | identical except one added HHDM line (diff of the two logs, addresses masked) | KVM diffed; TCG run, not diffed |
| boot suite (`-DAX_BOOT_TEST=1`) | exit 0, 19 PASS 0 FAIL 8 SKIP | exit 0, 19 / 0 / 8 | yes |
| full flags (`AX_BOOT_TEST AXV_SELFTEST ENABLE_INTERRUPTS MM_SELFTEST FPU_SELFTEST MM_FATAL`) | 192 PASS 0 FAIL 4 SKIP | 192 / 0 / 4 | yes |
| `usermode.sh`, `--negative`, `--negative-ptr8`, `--negative-fork` | qemu 33 / 35 / 35 / 35, controls OK | same | scripts auto-select KVM here; TCG not run |
| `usermode-int.sh` | qemu 33 | qemu 33 | |
| wxaudit (audit build, before = c997986b, after = F1) | 35 PASS 11 FAIL, guest exit 35 | 39 PASS 7 FAIL, guest exit 35 | yes |
| build warnings | 0 | 0 | |

The full-flag count of 192 differs from the 197 quoted in DECISIONS.md integration 10 because that was an older tree; both
sides here are measured on main now. axv-test exits 1 for the full-flag build because no `boot` END line is expected
there; the PASS/FAIL counts are what is compared.

wxaudit cases that flip from FAIL to PASS in the postmm phase: `no_rwx_upper_half`, `hhdm_nx`, `nx_exec_heap`
(a `ret` in a heap page now faults with error 0x11), `nx_exec_hhdm_page`. HHDM bytes: RWX 0xff82000 before, RW-NX 0xff82000 after.
The 7 remaining FAILs are: `cpu_smep_on` and `cpu_smap_on` (both phases), `text_alias_not_writable` (F2), and the handoff-phase
`no_rwx_upper_half` and `hhdm_nx`, which by design describe Limine's tables before our code runs and stay FAIL.

UNVERIFIED: real hardware, SMP (other CPUs, no TLB shootdown yet: the change must run before APs start, which it does today
since there is no SMP bring-up), behaviour of XD on 1 GiB leaves (none exist in this QEMU configuration, 1G=0), and RAM above
256 MiB. Only 2 MiB and 4 KiB leaves were exercised.

## Verification of THIS fix-only branch (agent/L04-W03-f1-hhdm-nx2, no audit code)

Measured on this branch's tip, QEMU q35 256M 1 CPU UEFI, KVM `-cpu host` and TCG `-cpu max`:
- `make iso` default and with `-DAX_BOOT_TEST=1`: rc 0, 0 warnings.
- Default boot (25 s, no markers so axv-test times out by design, exit 2): log identical to main a1851973 (addresses
  masked) except the one added line `arch: HHDM made non-executable (2621 leaves changed, 0 already NX)`; same on TCG.
- Boot suite (`-DAX_BOOT_TEST=1`): exit 0, 19 PASS 0 FAIL 8 SKIP on KVM and on TCG, same as main.
- `coredumpctl list --since -1min`: no entries from these runs.
Full-flag, usermode and wxaudit numbers above come from the stacked audit+fix tree (agent/L04-W03-f1-hhdm-nx); the fix
code is byte-identical between the two branches except the explanatory comment in `arch_init.c`.

Residual risks (UNVERIFIED): 1 GiB leaves and RAM above 256 MiB were not exercised (this QEMU setup has only 2 MiB and
4 KiB leaves, 256 MiB); real hardware; SMP: the call must stay before any AP is started (no TLB shootdown), now noted in
`arch_init.c`.

## Update: 1 GiB leaves and RAM above 256 MiB
1 GiB leaves: verified on KVM `-cpu host -m 4G`, UEFI (Limine then maps 2 leaves at 1 GiB): "3519 leaves changed, 0 already NX", the 1G leaf
count stays 2, RWX bytes 0 after, NX control cases pass (audit build). TCG with 4G was not run. Real hardware is still UNVERIFIED.
