# L06-W04 HANDOFF

scripts/run-qemu.sh is the QEMU/OVMF runner. See `scripts/run-qemu.sh --help`.
Confirmed on real boot: debug-exit 0x10 -> 33, 0x00 -> 1. Serial log has firmware escape codes, grep banner as substring.
