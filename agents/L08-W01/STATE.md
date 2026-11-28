# L08-W01 STATE
- Date: 2026-11-28
- Task: T004 part: tests/boot/run.sh (QEMU invocation)
- Status: run.sh implemented, dry-run + real QEMU boot verified (9front ISO via OVMF reaches bootloader on serial). REVIEW.
- Open: guard.py (W10) CLI assumed `guard.py -- <argv>` (untested, guard.py absent). firmware discovery is inline, not via W11 firmware.sh. shellcheck/pyflakes not installed here.
