<!-- SPDX-License-Identifier: MIT -->
# T034 F2: read-only HHDM alias for the kernel text and rodata frames

Worker L04-W03, 2026-11-28. Base main 63a3c41a (integration 58, includes F1; F2 runs after F1 and carries NX unchanged). Fix-only branch: `kernel/mm/hhdm_ro.c`, `kernel/include/ax/hhdm_ro.h`, one call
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

## Evidence (rebased tip vs fresh baseline main 63a3c41a; QEMU q35 256M 1 CPU UEFI; KVM `-cpu host` and TCG `-cpu max`)
| Check | main | F2 |
|---|---|---|
| builds (default, boot, full) | 0 warnings | 0 warnings |
| default boot log | reference | identical except `arch: HHDM alias of kernel text/rodata made read-only (57 pages, 1 table splits)` after the F1 line |
| boot suite | 19 PASS 0 FAIL 8 SKIP | same, KVM and TCG |
| full flags | KVM 199/0/4, TCG 197/0/5 | same, same |
| usermode.sh, --negative, --negative-ptr8, --negative-fork | 33 / 35 / 35 / 35 | same |
| usermode-int.sh | 33 | 33 |
| coredumpctl --since -1min | none from my runs | none |

wxaudit (harness not on this branch; stacked trees, KVM and TCG, guest exit 35): main+audit 39/9 (F1 already in main) -> main+audit+F2
(+F1 via main) 41 PASS, with exactly two cases flipped FAIL->PASS: `postmm.text_alias_not_writable`, `postmm.rodata_alias_not_writable`
(write via HHDM alias faults, err 0x3). The F2 stacked tree has no SMEP control case, so its total is 47 not 48. F1's flips
(HHDM NX cases) are already in main and visible as PASS in both.

## Residual risks, UNVERIFIED
Real hardware; SMP (BSP only, must run before APs start since there is no TLB shootdown, now noted in `arch_init.c`); 1 GiB leaf
splitting (code path written, never exercised: this QEMU setup has only 2 MiB and 4 KiB leaves); RAM above 256 MiB; the
large-page split itself ran once (1 table split, the 2 MiB leaf containing the image) on KVM and TCG.

## Update: 1 GiB split status
The 1 GiB split path is verified only by the host unit test `tests/host/hhdm_split` (`split()` from `kernel/mm/hhdm_ro.c`, 11 cases plus two mutant
controls). The boot tests never split a 1 GiB leaf: with KVM `-m 4G` the HHDM does contain 1 GiB leaves, but the kernel image sits under a 2 MiB leaf,
so F2 does its single 2 MiB split there (60 pages, 1 table split). Real hardware UNVERIFIED.
