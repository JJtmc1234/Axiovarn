<!-- SPDX-License-Identifier: MIT -->
# Boot path (T001)

Limine boots a minimal x86-64 kernel in QEMU. The kernel prints a banner on COM1. Everything here runs in QEMU only; no physical disk is touched (the only drive is the read-only ISO).

Everything below was run by L06-W11 on Mother on 2026-11-28 against `agent/L06` at 089acb3 or later, unless it is under "Not tested".

## Rules for running it
- QEMU never opens a window. `scripts/run-qemu.sh` always passes `-display none` (`--headless` and `--display none` are accepted no-ops; other display arguments are refused). The serial log is how you see what the guest did.
- Never write images, ISOs or logs under `/tmp` (RAM-backed). Build output goes under `build/`. Logs you keep go under `~/.cache/axiovarn/<your id>/`, under 5 GB, deleted after each run. `run-qemu.sh --serial-file` and `-D` accept only paths under `build/` or `~/.cache/axiovarn/`; its OVMF VARS copy lives under `~/.cache/axiovarn/run-qemu` (`AX_CACHE`).
- `run-qemu.sh` extra QEMU arguments (after `--` or in `QEMU_EXTRA`) are default-deny; see `--help` for the whitelist.

## Prerequisites
Present on Mother and used by the runs below: clang, ld.lld, xorriso, Limine (`/usr/bin/limine`, `/usr/share/limine`), qemu-system-x86_64, OVMF at `/usr/share/edk2/x64/OVMF_CODE.4m.fd` and `OVMF_VARS.4m.fd`, `/dev/kvm` (the runner falls back to TCG otherwise), gdb. I did not check minimum versions.

## Licensing
Per `docs/LICENSING.md`: the original kernel is GPL-3.0-only; original development tools, tests and scripts are MIT; third-party components keep their upstream licenses. The syscall exception is a draft and is not adopted. Limine is used from the system install (`/usr/bin/limine`, `/usr/share/limine`) and is not copied into the repo; the protocol header in `third_party/limine-protocol/` carries its own LICENSE file there.

## Layout
- `boot/limine.conf`: Limine config (one entry loading `boot():/boot/kernel.elf` with the limine protocol)
- `kernel/arch/x86_64/`, `kernel/core/`, `kernel/include/ax/`: kernel sources (`kmain` is in `kernel/core/main.c`)
- `third_party/limine-protocol/`: protocol header with its own LICENSE
- `scripts/build-kernel.sh` -> `build/kernel.elf`; `scripts/mkiso.sh` -> `build/axiovarn.iso`; `scripts/run-qemu.sh`
- `tests/boot/{smoke.sh,matrix.sh}`, `tests/host/run-all.sh`

## Build
From the repo root:
```
bash scripts/build-kernel.sh          # build/kernel.elf
bash scripts/mkiso.sh                 # build/axiovarn.iso, hybrid BIOS+UEFI
BOOT_TIMEOUT=0 bash scripts/mkiso.sh # same, Limine menu timeout 0 (used for all my runs)
```
Boot-test kernel (runs the in-kernel boot suite and exits QEMU):
```
BUILD=build/test CFLAGS=-DAX_BOOT_TEST=1 bash scripts/build-kernel.sh
BUILD=build/test BOOT_TIMEOUT=0 bash scripts/mkiso.sh   # -> build/test/axiovarn.iso
```

## Run
```
scripts/run-qemu.sh --serial-file ~/.cache/axiovarn/<id>/serial.log
```
It prints `run-qemu: accel=kvm iso=...`; `--no-kvm` forces TCG. `--iso PATH` picks another ISO.

Exit statuses I observed:
- **124** (from `timeout 30 ...`): the default kernel prints its lines and idles, so QEMU never exits by itself. Normal for the default build.
- **33**: the boot-test build finished with all cases passing (guest wrote 0x10 to the isa-debug-exit port). Observed.
Documented in the script's help but not observed: 35 (guest fail), 1 (guest value 0).

## Expected serial output
The log has terminal escape codes and Limine's verbose lines have no newlines, so grep substrings or strip with `sed 's/\x1b\[[0-9;?]*[A-Za-z]//g'`. Real fresh output (KVM, UEFI), stripped, kernel lines only:
```
Axiovarn kernel booted
[INFO] arch: GDT/IDT/exceptions live; PIC/LAPIC/IOAPIC/IRQ/timer/HPET/T005 disabled (AX_ARCH_ENABLE_INTERRUPTS=0)
Axiovarn firmware: UEFI64
Axiovarn boot: hhdm=0xffff800000000000 rsdp=0xfe6b014
Axiovarn memmap: 35 entries, usable=208 MiB
Axiovarn fb: 1280x800 bpp=32
```
Before the banner come Limine's own `limine: ...` and `acpi: ...` lines (base revision 4, HHDM top 0x40000000, RSDP/XSDP found), but with `BOOT_TIMEOUT=0` no Limine menu header is printed. Values vary per run and per QEMU config. Firmware is `UEFI64` or `BIOS`. `Axiovarn fb: none` means no framebuffer.

Boot-test build, real output (exit 33):
```
AXV-TEST BEGIN boot
AXV-TEST PASS boot.firmware_known
AXV-TEST PASS boot.hhdm_nonzero
AXV-TEST PASS boot.rsdp_found
AXV-TEST PASS boot.memmap_nonempty
AXV-TEST PASS boot.memmap_not_truncated
AXV-TEST PASS boot.usable_memory_nonzero
AXV-TEST PASS boot.fb_present
AXV-TEST END boot pass=7 fail=0 skip=0
```

## Tests
- `bash tests/boot/smoke.sh -i build/axiovarn.iso -l LOG` boots headless and passes only if the real log has `Axiovarn kernel booted`. Exit 0 pass, 1 fail, 2 timeout. `-p` also fails on a kernel panic or `[exception]` line. `-c LOG` judges an existing log without QEMU. Ran plain, with `-p`, and with `-c`: all exit 0.
- `bash tests/boot/matrix.sh` (BIOS/UEFI x KVM/TCG, 1 run each, `OUTDIR` and `KEEP_RAW=1` available): all four cells PASS, exit 0. The kernel firmware line is authoritative (`ok(BIOS)`, `ok(UEFI64)`); the `LIMINE-FW` column reads MISSING, which is informational because no Limine menu header is printed with `BOOT_TIMEOUT=0`. Set `OUTDIR` under `~/.cache/axiovarn/`.
- `sh tests/host/run-all.sh`: runs string, printk and serial host tests, all PASS (3 passed, 0 failed). Scratch goes under `~/.cache/axiovarn/L06-W05/`.

## Debug
```
scripts/run-qemu.sh --debug --serial-file ~/.cache/axiovarn/<id>/dbg.log &
gdb -q -batch -ex 'set architecture i386:x86-64' -ex 'file build/kernel.elf' \
    -ex 'target remote 127.0.0.1:1234' -ex 'hbreak kmain' -ex continue -ex 'bt 2'
```
The stub listens on 127.0.0.1 only and the CPU starts halted. I ran this: gdb attached (first stop at the reset vector, rip=0xfff0), `hbreak kmain` hit at `kernel/core/main.c:8`, and `bt` showed `boot_main()` at `kernel/arch/x86_64/boot.c:147` calling it. I stopped QEMU by killing its PID. I did not verify a stop at `_start` specifically.

## Not tested
- guest exit 35 (a failing boot case) and exit 1
- the default Limine menu timeout (all my ISOs used `BOOT_TIMEOUT=0`), and what Limine prints then
- `--serial stdio`, `MEM`/`SMP` overrides, `--no-debug-exit`, `--no-kvm` this round (matrix covered TCG)
- the top-level `make` targets and `kernel/Makefile.inc`
- other QEMU, OVMF, Limine or toolchain versions
- real hardware (never, by rule)
