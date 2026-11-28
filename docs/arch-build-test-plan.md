<!-- SPDX-License-Identifier: GPL-3.0-only -->
# T013 Architecture isolation: build system and test plan

Author: L14-W09. Status: DESIGN ONLY. Nothing here is implemented; no Makefile, Kconfig, script or kernel/arch file was edited.
Evidence marked **[ran]** was produced by commands I ran in this worktree on 2026-11-28 (clang on Mother). Everything else is a proposal or an unverified expectation and is marked as such.

Scope per L14: how Kconfig/Makefile (T002, L02) select an arch, per-arch toolchain triples and flags, per-arch QEMU boot test plan on the T004 harness (L08), and a compile-only check proposal. The kernel-side split (headers, `kernel/arch` layout) belongs to W05 to W08.

## 1. What the build does today (read-only findings)

- `Makefile:12` `ARCH ?= x86_64`. `defconfig` reads `configs/$(ARCH)_defconfig`. `Kconfig` separately has `ARCH_X86_64` (bool, default y) and a hidden string `ARCH` derived from it. Nothing checks that the make variable and the config symbol agree.
- `kernel/Makefile.inc` hardcodes x86-64: `KLINKER = kernel/arch/x86_64/linker.ld`, `KTARGET = x86_64-unknown-none-elf`, and the base flags `-mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel` sit in `KCFLAGS_BASE` for every file. `KASFLAGS_BASE` also uses `$(KTARGET)`.
- `KSRC` is `find kernel -name '*.c'`, so **every** `kernel/arch/*/` directory would be compiled into the kernel. The only hook is `KSRC_EXCLUDE`. As soon as `kernel/arch/aarch64/` exists, an x86-64 build breaks.
- `kernel/*/Makefile.inc` is globbed one level deep; `kernel/arch/<a>/Makefile.inc` would not be picked up. Same for Kconfig: `source "kernel/*/Kconfig"` reaches `kernel/arch/Kconfig` only, not `kernel/arch/<a>/Kconfig`.
- Kconfig subset has no `choice`; exclusivity of `ARCH_*` is not enforced.
- Scripts that are x86-only: `scripts/run-qemu.sh` (q35, OVMF x64, `isa-debug-exit`, `qemu-system-x86_64`), `scripts/mkiso.sh` inputs (`BOOTX64.EFI`, `limine-bios*`), `tests/boot/matrix.sh`, `tests/boot/firmware.sh` (OVMF x64 paths), `guard.py` (argv check names `qemu-system-x86_64`), `make/targets.mk` `run`/`debug` (guest-pass status 33 is the x86 debug-exit value).
- Arch-leaking code outside `kernel/arch/` **[ran]**: `rg -l '__asm__|asm volatile' kernel --glob '!arch/**'` lists `kernel/sched/switch.c`, `kernel/sched/sched_selftest.c`, `kernel/core/debug_exit.c`, `kernel/core/panic.c`, `kernel/core/main.c`, `kernel/include/ax/sched.h`, `kernel/include/ax/cpu.h`.

## 2. Arch selection design

Principle: one source of truth, no silent mismatch.

1. **Selector** stays `make ARCH=<a>` (and the `ARCH_*` Kconfig symbol written by `configs/<a>_defconfig`). `config-check` (new phony, L02) fails if the make `ARCH` differs from `CONFIG_ARCH` in `.config`. Without it, `make ARCH=aarch64` against an x86 `.config` would build the wrong thing quietly.
2. **Kconfig**: add `kernel/arch/Kconfig` declaring `ARCH_X86_64`, `ARCH_AARCH64`, `ARCH_I686` (bool) with hidden `ARCH` string defaults per symbol; move the existing arch menu there. Per-arch options (`kernel/arch/<a>/Kconfig`) need either a glob of `kernel/arch/*/Kconfig` or a `source` line per arch inside `if ARCH_<A>` guards; both are within the stated subset only if `depends on` is used per symbol. Exclusivity: enforced by `config-check` (a count of `ARCH_*=y` must be exactly 1) since `choice` is unsupported. Ask L02 whether adding `choice` is cheaper.
3. **Per-arch Makefile fragment** `kernel/arch/<a>/Makefile.inc`, included explicitly from `kernel/Makefile.inc` as `include kernel/arch/$(ARCH)/Makefile.inc`. It must set only these variables (append-only otherwise, per the L02 rule not to set the default goal):

   | Variable | Meaning |
   |---|---|
   | `KTARGET` | clang `--target` triple |
   | `KARCH_CFLAGS` | arch flags, appended after `KCFLAGS_BASE` |
   | `KARCH_ASFLAGS` | assembler flags |
   | `KLINKER` | linker script |
   | `KARCH_LDFLAGS` | e.g. `-z max-page-size=`, `-m <emulation>` |
   | `KARCH_QEMU_*` | machine, cpu, firmware, exit convention for the test side (section 5) |

4. **Source selection**: `KSRC`/`KASM` filter changes from "exclude by list" to "exclude every `kernel/arch/*` except `kernel/arch/$(ARCH)`":
   `KSRC := $(filter-out $(addsuffix /%,$(filter-out kernel/arch/$(ARCH),$(wildcard kernel/arch/*))),$(KSRC))`. Pure make, no new tool.
5. **Move x86-only flags out of `KCFLAGS_BASE`** into the x86_64 fragment. `KCFLAGS_BASE` keeps only arch-neutral flags (`-std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin -Wall -Wextra -O2 -g -MMD -MP`). This is the one change L02/L06 must make for any second arch; it is behavior-preserving for x86-64 and `tests/make/test_cflags.sh` uses a stub kernel rule and will not catch a flag move, so verify by diffing the real compile line (`make V=1`) before and after.
6. **Build dirs**: build per arch into `build/$(ARCH)/` (or `BUILD=build-<arch>`), so objects of different arches never mix. Today `BUILD=build` is arch-blind; `make clean` guard semantics stay unchanged because it already works on any BUILD inside the tree.
7. **Defaults and names**: `configs/aarch64_defconfig`, `configs/i686_defconfig` mirror `configs/x86_64_defconfig`. `make defconfig ARCH=aarch64` already works through the `configs/$(ARCH)_defconfig` rule.
8. **`make doctor`** (L02-W09's `check-tools.sh`) gains optional per-arch checks: `qemu-system-aarch64`, `qemu-system-i386`, the aarch64 edk2 firmware, `ld.lld` (multi-arch already). Optional notes, never required for the x86-64 build.

## 3. Toolchain triples and flags

One toolchain for all arches: clang + ld.lld (both multi-target). **[ran]** `clang --print-targets` lists x86, x86-64, aarch64; no `*-gcc` cross compilers are installed on Mother, and none are needed.

| Arch | Triple (`KTARGET`) | Status |
|---|---|---|
| x86_64 | `x86_64-unknown-none-elf` | in use |
| aarch64 | `aarch64-unknown-none-elf` | **[ran]** accepted by clang, compiled arch-independent files and an empty TU to an object |
| i686 | `i686-unknown-none-elf` | **[ran]** accepted by clang for syntax checks |

Flag proposals (all **unverified until each arch has a kernel**; the arch teams own the final values):

| | x86_64 (current) | aarch64 | i686 |
|---|---|---|---|
| float/SIMD off | `-mno-sse -mno-mmx -mno-80387` | `-mgeneral-regs-only` | `-mno-sse -mno-mmx -mno-80387` |
| red zone / code model | `-mno-red-zone -mcmodel=kernel` | `-mcmodel=small`; high-half link address needs a decision from the arch team (`-mcmodel=tiny/small` reach limits) | `-m32`-implied; no red zone concept |
| alignment | default | `-mstrict-align` until the MMU and caches are on (decision) | default |
| atomics | n/a | `-mno-outline-atomics` (no libgcc/compiler-rt in kernel) | default |
| link | `-z max-page-size=0x1000` | page size 4 KiB granule; `-z max-page-size=0x1000` | `-m elf_i386`, `-z max-page-size=0x1000` |
| risk | | none known | 64-bit integer division/shift compile to `__udivdi3`/`__lshrdi3`-style helper calls on 32-bit; the kernel needs its own tiny builtins or `-fno-builtin` guards, because there is no compiler-rt. Check at the first link. |

Bootloader risk (not verified, to confirm with L06): Limine ships `BOOTAA64.EFI` and `BOOTIA32.EFI` on Mother (**[ran]** `ls /usr/share/limine`), but to my knowledge the Limine boot protocol targets 64-bit kernels, so i686 probably needs Multiboot2 or a different loader. Treat i686 boot as an open question, not a plan.

## 4. Compile-only check (the cheapest per-arch gate)

Goal: catch "this file silently assumes x86" long before an arch kernel boots. It runs on any host with clang, in seconds, and needs no QEMU.

**Why `-c` and not `-fsyntax-only`** **[ran]**: top-level `__asm__("pushq %rbp ...")` in `kernel/sched/switch.c` passes `-fsyntax-only` on `aarch64-unknown-none-elf` (asm text is not parsed) but fails with `-c` (`unknown token in expression`). Inline asm *constraints* are rejected earlier: `kernel/core/debug_exit.c` fails even `-fsyntax-only` on aarch64 (`invalid input constraint 'a' in asm`). So the check compiles to an object in a scratch dir (`~/.cache/axiovarn/<id>/`, deleted afterwards).

Proposed script `scripts/check-arch-compile.sh` (not written; to be owned by L02 or L08 on L14's request):

```
for ARCH in x86_64 aarch64 i686:
  for each .c in the ARCH-INDEPENDENT set:
    clang --target=$TRIPLE -std=gnu11 -ffreestanding -fno-builtin -Wall -Wextra -Werror \
          -Ikernel/include [-include <generated autoconf>] -c FILE -o $SCRATCH/...
  report PASS/FAIL per (arch, file); exit 1 if any FAIL unless listed in an allowlist
```

Arch-independent set: every `kernel/**/*.c` and `*.S`-free file outside `kernel/arch/`. Files known to be arch-bound are put in `tests/arch/known-arch-bound.txt` with an owner and an exit condition, so the check cannot be satisfied by silently skipping. A file may only leave the list by being fixed.

Current baseline **[ran]** with `-Wall -Wextra -ffreestanding -fno-builtin`, `-Ikernel/include`:

| File | x86_64 | aarch64 | i686 |
|---|---|---|---|
| kernel/core/printk.c | ok | ok | ok |
| kernel/lib/string.c | ok | ok | ok |
| kernel/core/panic.c | ok (syntax-only) | ok (syntax-only; contains asm, so **needs `-c` to judge**) | ok (syntax-only) |
| kernel/sched/sched.c | ok | ok | ok |
| kernel/core/debug_exit.c | ok | **FAIL** x86 `outl` constraint | ok |
| kernel/sched/switch.c (x86 asm) | ok | **FAIL with `-c`** | not run with `-c` |

Zero warnings were printed for the four files that passed, including i686 (so the `size_t` / `unsigned long` assumption noted in `kernel/core/printk.c:101` did not fire on 32-bit at these warning levels). Only `-fsyntax-only` was run on the other rows; the table is a baseline for the proposal, not a finished audit. Findings to relay: `debug_exit.c`, `switch.c`, `sched_selftest.c` (rdmsr, outb), `panic.c`, `main.c`, `cpu.h` and `sched.h` hold x86 asm outside `kernel/arch/` and must move behind `arch_*()` hooks (that is W05 to W08's design; flagging it so it is not missed).

Second layer, **host compile of arch-independent logic**: the existing `tests/host/run-all.sh` and `tests/host/sched/run-host.sh` build kernel files with the host compiler (x86-64 here). Proposal: also run the same host tests with `-m32` (i686 data model, if a 32-bit host libc is present; otherwise skip with a visible SKIP, never a pass) to catch pointer-size and `size_t` assumptions. AArch64 host execution is possible via `qemu-aarch64` user mode (**[ran]** `qemu-aarch64` and `qemu-aarch64-static` exist) with `clang --target=aarch64-linux-gnu`, but that needs an aarch64 libc sysroot, which Mother does not have. Mark as later.

Third layer, **link check**: once an arch has a linker script and a `_start`, link the kernel with the per-arch `ld.lld` flags and run `llvm-objdump -f`/`readelf -h` to assert the ELF machine type matches the arch (EM_X86_64, EM_AARCH64, EM_386). Catches a wrong-triple object sneaking in.

## 5. Per-arch QEMU boot test plan (on the T004 harness)

State of the harness at time of writing: T004 is in REVIEW and not yet on main; `tests/boot/` on main has `smoke.sh` and `matrix.sh`. The L08 worktree has `axv-test` with case files (`image=`, `timeout=`, `expect_suites=`, `firmware=uefi|bios`, `accel=`, `memory=`, `smp=`), `run.sh`, `guard.py` (rejects unsafe QEMU argv), `firmware.sh`, `supervise.py`, `axv_parse.py`. I read these only; the plan assumes the case format stays stable and asks L08 for the changes below.

**Arch-independent parts (reuse as is)**: serial log is the source of truth, `AXV-TEST` markers, `axv_parse.py` verdicts, supervisor timeouts, `-display none`, ISO read-only, no physical disks, scratch under `~/.cache/axiovarn/`.

**Arch-dependent parts** (add `arch=` to the case format, default `x86_64`; `run.sh` dispatches on it):

| | x86_64 | aarch64 | i686 |
|---|---|---|---|
| QEMU binary | `qemu-system-x86_64` | `qemu-system-aarch64` (**[ran]** installed) | `qemu-system-i386` (**[ran]** installed) |
| Machine | `q35` | `virt` | `pc` or `q35` |
| CPU | `host` (KVM) / `max` (TCG) | `max` (TCG; KVM unavailable on an x86 host) | `qemu32`/`max`; KVM possible via x86 host |
| Firmware | OVMF x64 (**[ran]** `/usr/share/edk2/x64/`) | edk2 aarch64 `QEMU_EFI.fd` (**[ran]** `/usr/share/edk2/aarch64/`, VARS template `QEMU_VARS.fd`; needs a pflash/`-bios` choice by L08) | no IA32 OVMF is installed (**[ran]** no `/usr/share/edk2/ia32`); use SeaBIOS (QEMU default) until one is provided |
| Serial | 16550 on COM1 (`-serial file:`) | PL011 on `virt` (same `-serial file:` option; the kernel needs a PL011 driver, address read from firmware or DTB) | 16550 |
| Guest exit signal | `isa-debug-exit,iobase=0xf4,iosize=4`; pass 33, fail 35 | no isa-debug-exit. Primary verdict: serial `AXV-TEST` markers (already the source of truth). Completion: PSCI `SYSTEM_OFF` (QEMU exits 0; cannot encode fail) with `-no-reboot`. Optional fail signal to evaluate: `-device pvpanic-pci` plus `-action panic=exit-failure` (QEMU 11.1.2 on Mother has both; not tried). **Avoid semihosting**: see section 8, it gives the guest host file access. | `isa-debug-exit` like x86_64 |
| Speed | KVM, seconds | TCG, expect 5 to 20 times slower; double or triple per-case timeouts | KVM or TCG |
| Boot media | Limine ISO (BIOS and UEFI) | Limine on UEFI (`BOOTAA64.EFI`), image built by `mkiso.sh` with an aarch64 branch; ISO or a FAT image | open (see bootloader risk in section 3) |

Test tiers per arch, in the order each arch must reach them (an arch is not "supported" until its tier-3 case passes in the matrix; claims need executable tests):

- **T0** compile-only (section 4), runs on every change, any host.
- **T1** link and ELF-type check.
- **T2** boot to banner: `kernel-smoke-<arch>.case`, `expect_suites=boot`, `Axiovarn kernel booted` on serial.
- **T3** the `boot` suite plus arch tests: exceptions/IDT (x86) or vector table (arm), timer tick, interrupt controller (APIC / GICv3), page-table smoke, SMP bring-up (`smp=4`).

Matrix additions proposed for `tests/boot/matrix.sh` or its successor: rows `x86_64 BIOS/UEFI x KVM/TCG` (exists), `aarch64 UEFI x TCG`, `i686 BIOS x TCG/KVM`. CI cost is dominated by aarch64 TCG; run T0 and T1 always, T2 and T3 for non-x86 on demand and nightly.

## 6. Safety rules for non-x86 runs (unchanged)

All three arches follow CLAUDE.md: QEMU only, always `-display none`, ISO or image as the only drive and read-only, firmware VARS copied into the run dir, no `/dev` paths, scratch under `~/.cache/axiovarn/<id>/`, no sudo. `run-qemu.sh` keeps its default-deny extra-arg whitelist; `guard.py` is a deny-list (section 8). Changes are made by the owners (L06, L08), never bypassed with `AXV_RUN_SH`.

## 7. Asks and open questions (relay through L14)

| To | Ask |
|---|---|
| L02 (T002) | Move arch-specific flags and the linker script out of `kernel/Makefile.inc`; arch-filtered `KSRC`; `kernel/arch/<a>/Makefile.inc` and Kconfig inclusion; `config-check` for `ARCH` vs `CONFIG_ARCH` and single `ARCH_*`; optional per-arch `doctor` checks; per-arch `BUILD`. |
| L08 (T004) | `arch=` in the case format and per-arch dispatch in `run.sh`/`firmware.sh`; exit signalling for aarch64 without semihosting (section 8); longer timeouts for TCG. `guard.py` needs a small rule, not a per-arch whitelist (section 8). |
| L06 (T001) | `mkiso.sh` per arch; aarch64 Limine UEFI; whether i686 can use the Limine protocol at all. |
| W05 to W08 | Move the x86 asm in `debug_exit.c`, `switch.c`, `sched_selftest.c`, `panic.c`, `main.c`, `cpu.h`, `sched.h` behind arch hooks; list is in section 4. |
| L04 | Agreement before any code under `kernel/arch/x86_64`. None is needed for this plan. |

Open: aarch64 code model and high-half link address, early `-mstrict-align`, i686 64-bit helper builtins, i686 bootloader.

## 8. Exact places in `scripts/run-qemu.sh` and `guard.py` that need per-arch handling

Design text for L08/L06 to act on later. Line numbers are from `scripts/run-qemu.sh` on main as of 2026-11-28 and `tests/boot/guard.py`, `tests/boot/run.sh` on the L08 branch (T004 is not merged; numbers will drift, so match on the quoted text).

**Decision: semihosting is withdrawn and must not be used for the aarch64 exit signal.** QEMU semihosting lets the guest open, read and write host files with QEMU's privileges, which would defeat the disk-safety guard. `guard.py` should reject `-semihosting` and `-semihosting-config` (8.3). Exit signalling for aarch64 is: serial `AXV-TEST` markers for the verdict, PSCI `SYSTEM_OFF` for completion. `-device pvpanic-pci` with `-action panic=exit-failure` as a failure signal is **UNTRIED**: it is an idea to evaluate, not a verified method.

**Correction to my earlier note to L14**: `guard.py` has no device or machine whitelist. It is a deny-list (drives must be read-only, no `/dev`, `/proc`, no passthrough, headless only) and never looks at `argv[0]`. A new arch therefore needs almost nothing there; the per-arch default-deny whitelist is only in `run-qemu.sh`.

### 8.1 `scripts/run-qemu.sh` (L06)

| Line | Today | Per-arch change |
|---|---|---|
| 23, 57 | `QEMU=${QEMU:-qemu-system-x86_64}` | default from arch: `qemu-system-aarch64`, `qemu-system-i386`. Needs an `ARCH` input (the Makefile already exports `ARCH`). |
| 26-27 | help text lists `OVMF_CODE`/`OVMF_VARS` as x64 paths | add per-arch firmware vars (aarch64: `/usr/share/edk2/aarch64/QEMU_EFI.fd`, `QEMU_VARS.fd`). |
| 60-61 | `OVMF_CODE`/`OVMF_VARS` defaults `/usr/share/edk2/x64/...` | per-arch defaults, chosen by `ARCH`. |
| 32-35, 106, 110-116 | extra-arg whitelist: `-cpu` value regex, `-device` type list `isa-debug-exit virtio-rng-pci qemu-xhci usb-kbd usb-mouse e1000 virtio-net-pci` | aarch64 needs `-device` types that exist there: `virtio-rng-pci`, `virtio-net-pci`, `qemu-xhci`, `usb-kbd` (same names work on `virt`); `isa-debug-exit` and `e1000` are x86-only and must be refused or ignored for aarch64. If pvpanic is chosen, add `pvpanic-pci`. |
| 40-48 | exit status docs: 33/35 via port 0xf4 | document the aarch64 convention (serial verdict plus PSCI off = exit 0, no fail code). |
| 179 | `-machine q35 ...` | `virt` for aarch64 (`-machine virt,gic-version=3` is a proposal: GIC version is an arch-team decision), `q35` or `pc` for i686. |
| 180-181 | two `if=pflash` drives (CODE readonly, VARS temp copy) | aarch64 UEFI uses the same two-pflash form; i686 has no IA32 OVMF installed, so no pflash (SeaBIOS). Make the pair conditional on `FIRMWARE=uefi`. |
| 182-183 | `ide-cd` boot device | `virt` has no IDE. Use `virtio-blk-pci` or `usb-storage`+`qemu-xhci` with the ISO/FAT image read-only (`readonly=on`); needs the whitelist at 114 to allow that device type. |
| 184 | `-accel kvm -cpu host` else `-accel tcg -cpu max` | aarch64 on x86 host: TCG only, force `-cpu max`; never try KVM. |
| 186-187 | `-serial stdio` / `-serial file:` | unchanged, works on `virt` (PL011). |
| 190 | `isa-debug-exit` appended when `debug_exit=1` | x86 and i686 only; skip for aarch64. |
| 191 | `-gdb tcp::$GDB_PORT -S` | unchanged. |

### 8.2 `tests/boot/run.sh` (L08, not guard.py)

| Line | Today | Per-arch change |
|---|---|---|
| 24, 96 | `AXV_QEMU` default `qemu-system-x86_64` | per-arch default from a new `AXV_ARCH`/`arch=` case key. |
| 55 | `fwtype` accepts `uefi|bios` | aarch64 is uefi only; reject `bios` there with a clear error. |
| 78-82 | `firmware.sh --env` (x64 OVMF search list, `firmware.sh:26-38`) | add an aarch64 search list (`/usr/share/edk2/aarch64/QEMU_EFI.fd`, `/usr/share/AAVMF/...` on Debian). |
| 97-98 | `-machine "q35,accel=$accel"`, `-cpu host` or `max` | per-arch machine; aarch64 TCG only. |
| 99-102 | two pflash drives | aarch64: same; i686: none. |
| 113-119, 121 | `ide-cd`/`ide-hd`/floppy boot devices and `isa-debug-exit` | per-arch boot device (virtio/usb on `virt`); no `isa-debug-exit` on aarch64. |
| 118-119 | `-kernel "$img"` direct boot (ELF via SeaBIOS only, line 56-57) | note: on `virt`, `-kernel` boots an Image/ELF without any firmware or Limine. This is a cheap T2 path for aarch64 that does not depend on L06's Limine work. Not tried. |
| 149-150 | rc 1 with empty serial = harness error, because x86 debug-exit only gives odd codes >= 33 | does not hold for aarch64 (exit 0 or 1 are possible guest outcomes). Rule must key on arch. |

### 8.3 `tests/boot/guard.py` (L08-W10)

Only these:
1. **Docstring line 8** names `qemu-system-x86_64`; code does not check it. Update text only, or add an explicit allowlist of QEMU binary basenames (`qemu-system-x86_64`, `-i386`, `-aarch64`) if L08 wants the guard to refuse an unknown emulator.
2. **New rule, `FORBIDDEN_OPTS` (line 56)**: add `semihosting` and `semihosting-config` (option names as `_opt_name` yields them). Reason: QEMU semihosting with the native target lets the guest open, read and write host files with QEMU's privileges. That defeats the guard's purpose (policy items 1 to 3), and the guard cannot see what the guest does at run time. This is why section 5 avoids semihosting for the exit signal.
3. **`FORBIDDEN_DRIVER_VALUES` (line 75)** and `FORBIDDEN_NAMES` (line 66): nothing to add for the three arches. `virtio-blk-pci`, `usb-storage` are fine as long as their drives pass `_check_drive` (read-only).
4. `_check_headless` (line 247): works unchanged for `-display none`.

Test additions for L08 (design): `--dry-run` command lines for each arch must pass `guard.py`; a case with `-semihosting` must be rejected.

### 8.4 Not yet checked

I did not run any aarch64 or i686 QEMU boot, and did not try `pvpanic-pci`/`-action panic=exit-failure`. `qemu-system-aarch64 -device help` lists `pvpanic-pci`, and `-action` accepts `panic=`, `reboot=`, `shutdown=` on QEMU 11.1.2; whether the guest-visible exit code distinguishes failure is unverified.
