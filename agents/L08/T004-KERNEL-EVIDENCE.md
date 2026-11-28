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

## Final run on the merged harness (L08, after leak, race and selftest fixes)
Same test ISO (L06 cfeb4c9, AX_BOOT_TEST=1). `axv-test cases/<case>.case`:
kernel-smoke-uefi PASS rc 0; kernel-smoke-bios PASS rc 0 (END boot pass=7 fail=0 skip=0 in both serial logs); boot-smoke PASS "banner-only smoke: banner seen" rc 0. Negative: ISO without boot suite + `--expect-suite boot` -> TIMEOUT rc 2.
`make -C tests/boot test` rc 0 from a clean fixtures dir: 228 unit tests OK (1 skip printed: fixture test needs built images, built later by selftest), selftest 10 ok + negative proof. No new core dumps from these runs, no leftover qemu, no files left in /tmp.
Known open: intermittent UEFI/OVMF boot hang (~10% under host load, vCPU running in firmware, cause not determined; W01's cpu/accel matrix pending).
