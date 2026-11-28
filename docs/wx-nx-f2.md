<!-- SPDX-License-Identifier: MIT -->
# T034 F2: read-only HHDM alias for the kernel text and rodata frames

Worker L04-W03, 2026-11-28. Base main 2835ce77 (integration 57). Fix-only branch: `kernel/mm/hhdm_ro.c`, `kernel/include/ax/hhdm_ro.h`, one call
in `kernel/arch/x86_64/arch_init.c` right after `ax_paging_init`. Independent of F1 (does not need it): it only clears the
write bit; whatever X/NX the HHDM leaves have is carried over unchanged when a large page is split. Textual overlap with F1:
both insert a block after `ax_paging_init` in `arch_init.c`; resolve by keeping both.

## Problem
The kernel image runs from its own mapping (text RX, rodata R/NX), but the same physical frames are reachable through the HHDM,
which Limine maps writable. A kernel write bug through that alias rewrites code or rodata and CR0.WP does not stop it
(wxaudit `text_alias_not_writable` FAILED: a byte rewritten through the alias, no fault).

## Change
`ax_hhdm_protect_image()` walks the pages of `[__text_start, __data_start)` (text, rodata, `ax_fixup`), looks up each frame with
`ax_translate`, and clears W on the HHDM leaf of that frame. If the leaf is a 2 MiB (or 1 GiB) page it is first split into 512
smaller leaves with identical attributes (PAT bit moved from bit 12 to bit 7 for a 4 KiB child; the new table page comes from the
PMM, filled completely before it is linked in), then `invlpg` per page and a local TLB flush at the end. Boot log gains one line
`arch: HHDM alias of kernel text/rodata made read-only (54 pages, 1 table splits)` (page count depends on image size).

NOT touched, on purpose: `.data`, `.bss` and `limine_requests` frames. They are writable through their own image mapping anyway, so a
writable alias adds no capability, and making it read-only risks breaking any code that reaches a static by physical address. If JJ
wants those aliases read-only too, it is a one-line range change plus a full-suite run. Decision for L04.

Does anything write the text/rodata frames through the HHDM? I found nothing by reading (`ax_phys_to_virt` users are the PMM,
heap, early allocator and page-table code, none of which handle image frames: they are not in the PMM pool). The full-flag suite,
boot suite and usermode scripts below pass unchanged, which is the runtime evidence.

## Evidence

A. THIS fix-only branch (`agent/L04-W03-f2-hhdm-ro2`) vs a fresh baseline of main 2835ce77. QEMU q35 256M 1 CPU UEFI; KVM
`-cpu host` and TCG `-cpu max`:

| Check | main 2835ce77 | F2 fix-only |
|---|---|---|
| default boot log (25 s, no markers, axv-test exit 2 by design) | reference | identical except one added line `arch: HHDM alias of kernel text/rodata made read-only (57 pages, 1 table splits)` (KVM diff, addresses masked; line also seen on TCG) |
| boot suite (`-DAX_BOOT_TEST=1`) | exit 0, 19 PASS 0 FAIL 8 SKIP | exit 0, 19 / 0 / 8 (KVM and TCG) |
| full flags (`AX_BOOT_TEST AXV_SELFTEST ENABLE_INTERRUPTS MM_SELFTEST FPU_SELFTEST MM_FATAL`) | 192 PASS 0 FAIL 4 SKIP | 192 / 0 / 4 (KVM and TCG) |
| usermode.sh, --negative, --negative-ptr8, --negative-fork | qemu 33 / 35 / 35 / 35, controls OK | same |
| usermode-int.sh | qemu 33 | qemu 33 |
| build warnings | 0 | 0 |

B. wxaudit (needs the audit harness, which is NOT on this branch; measured on the stacked tree `agent/L04-W03-f2-hhdm-ro`, base
main a1851973, KVM and TCG, guest exit 35 in all): before F2 (audit commit + rodata case, no fix) 35 PASS 12 FAIL, after F2
37 PASS 10 FAIL. Flipped to PASS: `text_alias_not_writable` and `rodata_alias_not_writable` (a write through the HHDM alias now
faults, err 0x3). The 10 remaining FAILs are F1 and SMEP/SMAP items: `cpu_smep_on` x2, `cpu_smap_on` x2,
`no_rwx_upper_half` x2, `hhdm_nx` x2, `nx_exec_heap`, `nx_exec_hhdm_page` (the last six are fixed by F1 on its own branch).
The stacked tree also passed the same boot/full-flag/usermode checks as A on a1851973.

C. `coredumpctl list --since -1min` after the runs: no entries from them.

## Residual risks, UNVERIFIED
Real hardware; SMP (BSP only, must run before APs start since there is no TLB shootdown, now noted in `arch_init.c`); 1 GiB leaf
splitting (code path written, never exercised: this QEMU setup has only 2 MiB and 4 KiB leaves); RAM above 256 MiB; the
large-page split itself ran once (1 table split, the 2 MiB leaf containing the image) on KVM and TCG.
