<!-- SPDX-License-Identifier: MIT -->
# Translator test plan (T019, part of cross architecture executable translation research)

Author: L15-W07 for L15. Date: 2026-11-28. Status: PLAN plus one tested prototype.

Claim labels: **[tested]** I ran it on Mother this session. **[sourced]** from public documentation,
cited, not re-fetched this session (re-verify before relying on it). **[inferred]** my reasoning, unverified.

## 1. Scope and honest status
A "translator" here means any future Axiovarn component that runs a foreign-architecture executable
(AArch64, RISC-V 64, i686, ...) on the x86-64 Axiovarn kernel, by interpretation, dynamic binary
translation or ahead-of-time translation. None exists. This plan defines how to test one.

What was actually run: one tiny AArch64 integer program (section 6) on QEMU's own AArch64 emulation.
That tests the **test program and harness**, not a translator. No translator was tested.

## 2. What is on Mother [tested: `which`, `clang --print-targets`, 2026-11-28]
- Present: `clang` and `ld.lld` (clang lists aarch64, arm, riscv32, riscv64 and x86 targets), `gcc` (host only), `llvm-mc`,
  `qemu-system-{x86_64,aarch64,riscv64,i386}` 11.1.2, user-mode `qemu-{aarch64,riscv64,i386,x86_64}`.
- Absent: `aarch64-linux-gnu-gcc`, `aarch64-none-elf-gcc`, `riscv64-*-gcc`, `arm-none-eabi-gcc`, `i686-*-gcc`, `nasm`.
- Consequence: freestanding foreign programs can be built with `clang --target=... -ffreestanding -nostdlib` plus `ld.lld`,
  no download needed [tested for aarch64 only]. riscv64, arm and i386 targets compile an empty C file [tested], but no
  program for them has been linked or run. A foreign **libc** is not present, so tests must not use one (see 3).
- A foreign libc/sysroot would be a large download; not done. Not needed for this plan.

## 3. Test program rules
1. Static and freestanding: no libc, no dynamic loader, no host headers beyond compiler builtins (`stdint`-style typedefs by hand).
2. Two flavours per architecture:
   - **bare** (no OS): runs under `qemu-system-<arch> -M virt`/`-kernel`. Output on the UART. Tests the instruction semantics only.
     This is what the prototype is. A translator that expects a Linux process cannot run these, but they give the reference output.
   - **user** (Linux-ABI syscalls): a static ELF that talks to the kernel with raw `svc`/`ecall`/`int 0x80` syscall instructions.
     This is the flavour a translator on Axiovarn actually consumes. Syscall numbers differ per architecture
     (AArch64 and RISC-V use the generic table, e.g. write=64, exit=93 [sourced, UNVERIFIED upstream: Linux `include/uapi/asm-generic/unistd.h`, not re-fetched]; i386 uses write=4, exit=1 [sourced, UNVERIFIED upstream: Linux `arch/x86/entry/syscalls/syscall_32.tbl`, not re-fetched]).
3. Each program prints exactly one line `TR <name> PASS` or `TR <name> FAIL <n>` (n = first failing check), then exits 0 on pass and 1 on fail.
   The checks use `volatile` inputs so the compiler cannot fold them to constants [inferred; I did not compare without volatile].
4. **No core-dumping signals.** Never raise or rely on SIGSEGV, SIGABRT, SIGILL, SIGBUS, SIGFPE-by-fault or any signal whose default action is core.
   Signal tests use SIGUSR1/SIGUSR2/SIGALRM-style signals with handlers only (section 4, signals). Integer divide-by-zero is **not** tested.
5. Expected output is recorded per test in `tests/translation/<arch>/<name>.expect` (one line). Expected values come from the C
   semantics and architecture manuals, and **must be confirmed once on a reference execution** (QEMU system or user mode, or real hardware)
   before being trusted. A translator is correct only if it matches that reference, not the author's belief.
6. Determinism: no timing, no randomness, no address printing, no uninitialised reads. FP tests use exactly representable values or compare bit patterns.

## 4. Correctness categories
Each row: what to check, first test names, expected output. All expected outputs are `TR <name> PASS` unless noted. [inferred] unless stated.

| Category | What it must catch | Tests (planned) | Notes |
|---|---|---|---|
| integer | wraparound, shift (logical vs arithmetic, shift counts of 0 and width-1), 64x64 to 128 multiply, signed divide rounding toward zero, clz/popcount, carry and overflow flags, sign/zero extension of narrow loads | `int01` [tested aarch64, bare], `int02` flags and extension, `int03` bit tricks | AArch64 has no flags unless `S` forms are used; i386 has EFLAGS (parity, adjust). Test flags only where the source ISA defines them. |
| FP | IEEE-754 add, mul, fma, convert, compare with NaN, rounding mode, denormals, signed zero | `fp01` exact values, `fp02` NaN compare, `fp03` fma single rounding | x87 80-bit extended precision (i386) cannot be matched by host SSE doubles; flag as a known divergence rather than a pass [sourced, UNVERIFIED upstream: Intel SDM vol 1, ch. 8, not re-fetched]. Never test FP exceptions that trap. |
| SIMD | lane-wise add/sub/mul, saturation, shuffles/permutes, horizontal reductions, widening, lane ordering | `simd01` NEON (aarch64), `simd02` RVV or none (riscv64), `simd03` MMX/SSE (i386) | The test must not use `-mgeneral-regs-only` (the prototype does). Needs FP/SIMD enabled at EL1 for bare tests via `CPACR_EL1` [sourced: Arm ARM]. RVV is optional and may be skipped with an explicit `SKIP`. |
| atomics | LL/SC vs CAS: fetch-add, exchange, compare-exchange success and failure, memory-order litmus (store buffering, message passing), 128-bit CAS | `atom01` single thread semantics, `atom02` two-thread message passing, `atom03` store-buffering | x86 is TSO; AArch64 and RISC-V are weaker. A translator to x86 that drops a barrier may still pass on x86 host. Litmus tests are probabilistic: run N iterations and require the **forbidden** outcome count to be 0 only for outcomes the source ISA forbids; treat the allowed-but-rare outcomes as non-failures. Passing proves nothing about absence of bugs. |
| syscalls | arg passing (6 args), return and `-errno`, `ENOSYS` for unknown numbers (no signal), struct layout of `stat`/`timespec`, `write` partial results, `exit_group` | `sys01` write+exit, `sys02` unknown number returns -38, `sys03` getpid/clock_gettime, `sys04` openat on a file in an initramfs | Per-arch numbers and struct layouts differ (AArch64 and RISC-V `stat` vs x86-64). Axiovarn's own ABI is `docs/SYSCALL-ABI.md`, which says unknown numbers return `-ENOSYS`, with no signal [sourced: that file]. |
| signals | handler runs, `sigreturn` restores registers, signal mask, `sigaltstack`, `SA_RESTART`, handler sees right `siginfo` | `sig01` raise(SIGUSR1) to self via `kill`, handler sets a flag, `sig02` handler clobbers all FP/SIMD regs and the main code verifies them afterwards, `sig03` mask and pending | Signal frames are architecture specific, so this is where a translator most often breaks [inferred]. Self-sent SIGUSR1 only. No faults. |
| threads | `clone`/futex create and join, TLS register (`TPIDR_EL0` on AArch64, `tp` on riscv, `%gs`/`%fs` on x86), concurrent atomic counter | `thr01` clone+futex join, `thr02` TLS isolation, `thr03` 4 threads x 100000 atomic increments equals 400000 | Needs Axiovarn clone/futex (T008 scheduler/threads). Mark `BLOCKED` until they exist; do not fake. |

Beyond-category checks worth adding once basics pass [inferred]: self-modifying code and `ic ivau`/`fence.i` cache maintenance
(a DBT must invalidate translated code), position-independent code, large static binaries, and a stack-heavy recursion test.

## 5. How to run in QEMU, headless, with serial logs
Common rules [tested: flags below were used in section 6; QEMU docs: https://www.qemu.org/docs/master/system/invocation.html [sourced]]:
- Always `-display none -monitor none` and `-serial file:<log>` (or `-serial stdio` to a pipe). Always wrap with `timeout`.
- Always `-no-reboot` so a crash ends the run instead of looping.
- No physical disks. Never pass a host block device. Use `-kernel`, `-initrd` or a file-backed drive under the scratch dir only.
- Scratch and logs: `~/.cache/axiovarn/<id>/` (cap 5 GB). Delete logs after use.

| Case | Command shape |
|---|---|
| bare aarch64 (tested) | `qemu-system-aarch64 -M virt -cpu cortex-a57 -m 64 -display none -monitor none -serial file:LOG -kernel T.elf -no-reboot` |
| bare riscv64 (untested) | `qemu-system-riscv64 -M virt -bios none -m 64 -display none -serial file:LOG -kernel T.elf` (UART at 0x10000000 [sourced: QEMU `hw/riscv/virt.c`]) |
| bare i386 (untested) | `qemu-system-i386 -display none -serial file:LOG -kernel T.elf` (multiboot, serial on port 0x3F8) |
| translator on Axiovarn | boot the Axiovarn ISO with the existing harness (`scripts/run-qemu.sh`, `tests/serial/run.sh`), put test ELFs in the initramfs, and have init run each and print its `TR` line to the serial console. Pass/fail is decided on the host by grepping the log. |
| reference run (oracle) | `qemu-aarch64 ./T.user.elf` (user-mode emulation, Linux syscalls) to record the expected output for **user** flavour tests. This is also a useful baseline to diff a translator against. [inferred] |

Pass rule on the host: the log must contain the exact `TR <name> PASS` line, the run must finish within the timeout, and the
log must contain no kernel panic marker. A missing line is a **fail**, never a skip. A deliberate skip prints `TR <name> SKIP <reason>`, and the
summary reports skips separately.
Negative control: every harness must show that a deliberately broken test prints FAIL and returns nonzero [tested for section 6].

## 6. Prototype: `tests/translation/aarch64/` [tested]
Files: `int01.c`, `start.S`, `link.ld`, `run.sh`.
Host requirements for `run.sh`: `bash`, `clang`, `ld.lld`, `qemu-system-aarch64`, `timeout`, `grep` (all present on Mother [tested]). Nothing else; no cross gcc.
What this prototype is: a test program for a future translator, run only on QEMU's emulated AArch64 (TCG). It is not a translator and no translator is tested anywhere in this plan. Built with host `clang --target=aarch64-none-elf -ffreestanding -nostdlib -O2 -mgeneral-regs-only` and `ld.lld`,
no cross gcc. It checks wraparound add, logical and arithmetic shift, 128-bit multiply high, signed divide truncation, clz and popcount, then powers the
machine off through PSCI `SYSTEM_OFF` (`hvc #0`, function id 0x84000008 [sourced: Arm PSCI spec DEN0022]).

Results, 2026-11-28, QEMU 11.1.2:
- `./run.sh` printed `TR int01 PASS`, exit 0. [tested] L15-W15 independently reran it: PASS, and its negative control printed `FAIL 4`; it also hand-checked the expected values, UART address, PSCI id and SPDX line (reported by L15, not by me).
- Negative control: I changed the first expected value in a scratch copy; the run printed `TR int01 FAIL 1`. [tested]
- Output goes to the PL011 UART at 0x09000000 on `-M virt` [sourced: QEMU `hw/arm/virt.c`; also worked here]. [tested]
- Limits: this runs on QEMU's emulated AArch64 (TCG) on an x86-64 host. It shows the program and harness work and gives the reference output.
  It does **not** test any Axiovarn translator, and the expected value was not cross-checked against real AArch64 hardware.
- Not done: riscv64/i386 programs, FP/SIMD/atomics/syscall/signal/thread tests, user flavour, a `.expect` file, integration into `make test`.

## 7. Suggested order of work
1. Keep the bare aarch64 `int01`; add `int02`, `fp01`, then the same three for riscv64 (clang already targets it).
2. Add a user-flavour `sys01` (write+exit) per arch, record oracle output via `qemu-<arch>` user mode.
3. Add `atom*`, `sig*`, `thr*` once the Axiovarn kernel has the syscalls (T008, T010).
4. Wire `tests/translation/run-all.sh` into `make test` after L02's Makefile (T002) settles.

## 8. Open questions for L15
- Is the first translation target AArch64 only, or also RISC-V and i686? (Changes which sections matter.)
- Is a Linux-ABI user flavour required, or only Axiovarn-native syscalls?
