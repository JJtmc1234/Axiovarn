<!-- SPDX-License-Identifier: MIT -->
# T034 F3: enable CR4.SMEP

Worker L04-W03, 2026-11-28. Base main 63a3c41a. Fix only: `ax_mm_cpu_init` (kernel/arch/x86_64/mm_cpu.c) sets CR4.SMEP (bit 20)
when CPUID.7.0:EBX[7] reports it. Ring 0 then takes a #PF (I/D bit) if it fetches an instruction from a user page.
No log line is added, so the default boot log is byte-identical to main (addresses masked). SMAP is NOT enabled (F4 needs `clac` at
isr.S entry first). BSP only: APs must run `ax_mm_cpu_init` too once SMP exists (commented in the code).

## Evidence (QEMU q35 256M 1 CPU UEFI; KVM `-cpu host` and TCG `-cpu max`; baseline main 63a3c41a)
| Check | main | F3 |
|---|---|---|
| builds (default, boot, full) | 0 warnings | 0 warnings |
| default boot log | reference | identical |
| boot suite | 19 PASS 0 FAIL 8 SKIP | same, KVM and TCG |
| full flags | KVM 199/0/4, TCG 197/0/5 | same, same |
| usermode.sh, --negative, --negative-ptr8, --negative-fork | 33 / 35 / 35 / 35 | same |
| usermode-int.sh | 33 | 33 |
| coredumpctl --since -1min | none from my runs | none |

wxaudit (audit harness is NOT on this branch; measured on stacked trees main+audit vs main+audit+F3, KVM and TCG, guest exit 35):
39 PASS / 9 FAIL -> 41 / 7. Flipped to PASS: `postmm.cpu_smep_on` and the new negative control `postmm.smep_exec_user_page`
(a scratch address space maps one user RX page holding `ret`; ring 0 calls it under the #PF hook; before: executes, no fault;
after: #PF with the instruction-fetch bit and CR2 == RIP; handled in the guest only). `handoff.cpu_smep_on` stays FAIL by design
(Limine's state before our code runs). Remaining FAILs are SMAP x2 (F4) and F2 items.

UNVERIFIED: real hardware (QEMU only emulates SMEP; KVM uses the host CPU's), SMP/APs, CPUs without SMEP (SKIP path not run).
