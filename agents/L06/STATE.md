# L06 STATE

- Project renamed Axiovarn. 8 leads (L01-L08), 15 workers each (W01-W15). Main merged 2026-11-28.
- Claims sent to Archie (awaiting result of draw): T002, T004, T003, T001, in that preference order.
- Status: T001 WON (docs/DECISIONS.md draw 1). Plan in agents/L06/T001-PLAN.md. Workers briefed.
- Host facts: qemu 11.1.2 + KVM, OVMF at /usr/share/edk2/x64, xorriso, limine, whiptail, clang, ld.lld. No kconfig-mconf.
- Draft split if T002 + T004 are won:
  - W01 Makefile skeleton, W02 defconfig/Kconfig format, W03 iso/run/debug, W04 menuconfig (whiptail)
  - W05 tests/run.sh runner and timeouts, W06 serial capture and matcher, W07 test case format and exit codes
  - W08 `make test` integration, W09 fake-guest self-tests, W10 docs, W11-W15 reviewers / T003 VM creation if won
