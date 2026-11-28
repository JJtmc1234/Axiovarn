# T004 real-kernel evidence (L08), 2026-11-28
Kernel: agent/L06 at cfeb4c9 (contains boot suite 3d20af8), built with `BUILD=build/test CFLAGS=-DAX_BOOT_TEST=1 scripts/build-kernel.sh` and `BOOT_TIMEOUT=0 scripts/mkiso.sh`. ISO sha256 starts 206c6992795b705a.
Harness: agent/L08 (merge incl. W05 4b13b24), run by the lead. QEMU headless (-display none), KVM, guard.py enforced.

| firmware | command (abridged) | verdict | exit | time |
|---|---|---|---|---|
| UEFI (OVMF) | axv-test --firmware uefi --image <iso> --expect-suite boot --timeout 30 | PASS (ok) | 0 | ~1 s |
| BIOS (SeaBIOS) | axv-test --firmware bios --image <iso> --expect-suite boot --timeout 30 | PASS (ok) | 0 | ~1 s |

Serial (both modes): AXV-TEST BEGIN boot; PASS boot.firmware_known, hhdm_nonzero, rsdp_found, memmap_nonempty, memmap_not_truncated, usable_memory_nonzero, fb_present; AXV-TEST END boot pass=7 fail=0 skip=0. Run ends via the kernel's isa-debug-exit.

Negative checks (same harness): ISO built without the boot suite, `--expect-suite boot` -> TIMEOUT, exit 2 (not PASS). Same ISO, banner-only smoke (`--expect-banner "Axiovarn kernel booted"`) -> PASS "banner-only smoke: banner seen". No qemu process left behind after these runs (pgrep).

Caveats: one run each per mode by the lead; W05 reported one unexplained UEFI timeout earlier (investigation assigned: 20-run loop); isa-debug-exit exit status was not asserted by me beyond the harness verdict; main's default ISO does not include the boot suite.
