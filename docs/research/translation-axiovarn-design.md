<!-- SPDX-License-Identifier: MIT -->
# Foreign-architecture executables on Axiovarn: design options (T019)

Author: L15-W06 for L15. Reviewed by L15-W15 (GO on e4f1a8af; cross-checks against SYSCALL-ABI, ARCHITECTURE, TARGET, the T013 citation, and a reproduction of the qemu-aarch64 binfmt test; reported via L15). Status: RESEARCH NOTES, no kernel code. Date: 2026-11-28.
Tool survey (QEMU, FEX, box64 and others) is L15-W05's document; not repeated here.
Labels: **[S]** sourced (read on 2026-11-28), **[I]** inferred by me, **[T]** tested on Mother (host Linux, not Axiovarn).
Axiovarn has no syscall layer, no ELF loader and no scheduler on main that I could run; nothing about Axiovarn itself is tested.

## Framing (Archie's direction via L15, 2026-11-28)

The primary case is an **x86-64 host** (the project goal is Windows applications via Wine on x86-64 first). x86 Windows applications under Wine run natively on an x86-64 host and need no ISA translation **[I]**; Wine translates the API, not the instruction set (W05 notes Wine is outside its matrix **[S, per W05]**). Translation therefore matters for **foreign-architecture guests**, mainly AArch64 programs on an x86-64 host (Part A). Part B is a short note for the future AArch64 port (x86 guests on an AArch64 host). i686 programs on an x86-64 kernel need ia32 compat support, not translation **[I]**; the i686 host is "not considered" in W05's matrix.

## 1. Basis

- Axiovarn is a modular monolith. Linux syscalls live beside native ones, with ELF loading in kernel. Wine is ported outside the kernel. Translation "will use existing open source technology where appropriate" (docs/ARCHITECTURE.md, docs/TARGET.md) **[S]**.
- x86-64 is primary, AArch64 secondary, i686 eventually (docs/TARGET.md) **[S]**. Primary case is an x86-64 host with AArch64 guests; the dev host is x86-64, so this direction is the testable one **[I]**.
- Syscall ABI: Linux x86-64 numbers 0..511 (105 implemented subset), ENOSYS for the rest with no signal, natives from 4096, x32 unsupported, errno identical to Linux (docs/SYSCALL-ABI.md) **[S]**. It documents only x86-64; AArch64 and i686 have different Linux numbering **[I]**.
- T013 isolation layer is a proposal by L14-W05: portable code never names registers, a per-arch contract `ax_arch_*`, `ax_boot_info`, one directory per arch (branch `agent/L14-W05`, `docs/arch-isolation-design.md`, not on main) **[S]**.

# Part A. AArch64 guests on an x86-64 host (primary)

Candidate: QEMU user mode is the only surveyed tool for this pair **[I, per W05's direction matrix, translation-existing-tools.md section 4, agent/L15-W05 a7e5c405]**. W05 marks its fit unverified. My [T] test (one static AArch64 binary on qemu-user 11.1.2, reproduced by W15) shows only that the pair works for a trivial binary on host Linux, not that it suits Axiovarn. License GPL v2 **[S]**.

## 2. Mechanism options

### M1. Userspace translator behind a binfmt-style handler (recommended first)
Kernel ELF loader recognises a foreign `e_machine` (62 x86-64, 183 AArch64, 3 i386) and execs a registered interpreter with the binary as argument.
- Linux model: `binfmt_misc` entry `:name:M:offset:magic:mask:interpreter:flags`, interpreter given by full path, flags `P` (keep argv[0]), `O` (pass open fd via AT_EXECFD), `C` (credentials from the binary, implies O), `F` (open interpreter at registration) **[S: docs.kernel.org/admin-guide/binfmt-misc.html, kernel 7.4.0-rc4 page]**.
- [T] On Mother (qemu-user 11.1.2, kernel 7.2.15) a freestanding static AArch64 binary (write + exit_group via `svc`) built with clang/lld executes by name and printed its string; the registered entry `qemu-aarch64` shows `interpreter /usr/bin/qemu-aarch64-static`, `flags: PF`, magic matching `e_machine` 0xb7. So the exec-time hook works on a mainstream kernel.
- Axiovarn needs: a registry (a file under a procfs-like mount, in keeping with "everything is a file"), a magic/mask matcher in the ELF loader, and argv/AT_EXECFD plumbing **[I]**. Registration must be root-only and removable (PHILOSOPHY: administrator control, no forced components) **[I]**.
- Pros: no foreign-ISA code in ring 0, a translator crash is an ordinary process crash, any open-source translator drops in, licenses stay outside the kernel (QEMU is GPL v2 [S: qemu.org user docs footer]; FEX and box64 are MIT [S: GitHub sidebars]).
- Cons: every syscall crosses guest to translator to host (cost to measure); credentials/setuid semantics need care (`C` flag exists for this [S]).

### M2. In-kernel support (translator or decoder in ring 0)
Not recommended. Adds a large, security-critical decoder/JIT to a kernel whose whole test surface is still booting **[I]**. Narrow in-kernel *hooks* are different and acceptable (section 4).

### M3. Hybrid: userspace translator plus small kernel assists
Translator in userspace (M1); kernel adds only what userspace cannot do cheaply: per-process syscall interception, a per-thread flag for TSO mode or foreign TLS, and loader support for a second personality (32-bit address space limits, vdso/AT_* for the guest). This is the target end state **[I]**.

## 3. Translation topics

**Syscall translation.** Translators map guest syscall numbers and struct layouts to host calls: QEMU "takes care of adjusting endianness, 32/64 bit parameter size and then calling the equivalent host system call" **[S: qemu.org user docs 11.1.92]**. Axiovarn consequences **[I]**:
- Table per guest arch (x86-64, i386, AArch64) mapped onto the 105-entry subset; unknown numbers return -ENOSYS like native (already policy).
- Struct layouts (stat 144 B, termios, siginfo 128 B) are x86-64 shaped in `abi_types.h`; i686 needs the 32-bit variants (stat64, compat iovec/timespec) and AArch64 uses the generic table with different numbers. Layout checks for those do not exist yet.
- A translator-side table (cheapest, stays outside the kernel) versus kernel "compat personality" tables (faster, in-kernel code): measure before choosing.
- Missing syscalls will surface as ENOSYS; the existing rate-limited debug log is the discovery mechanism.

**Signals.** QEMU relies on the host kernel for most signal syscalls and supports normal and real-time signals **[S]**. Need: guest `sigaction`/frame layout conversion, `rt_sigreturn` with the guest frame, async signal delivery at translation-block boundaries (the translator must know the guest PC) **[I]**. Axiovarn's `ax_ksigaction` (32 B) and `ax_siginfo` (128 B) are the x86-64 forms.

**Threads.** QEMU emulates `clone` with a real host thread and does not support namespace flags **[S]**. Axiovarn's scheduler/threads (T008) is not on main as runnable; translator needs clone/futex/set_tid_address/TLS (`fs_base` on x86-64 guests; `TPIDR_EL0` on AArch64 guests) **[I]**.

**Memory ordering.** Guest x86 is TSO; AArch64 hosts are weaker. QEMU docs warn host/guest memory-model differences "can cause issues" **[S]**. FEX's README mentions per-app config that can skip "costly memory model emulation", implying it has such a mode; details not read **[S, partial]**. Rosetta documentation page returned no content, so Apple's approach is UNREAD. Options **[I]**: (1) always insert barriers/acquire-release (slow, safe), (2) hardware TSO mode where the CPU has it (needs a per-thread kernel switch, a kernel assist for C), (3) per-application opt-out for single-threaded programs. Measure all three.

**Self-modifying code and JIT guests.** The QEMU page I read does not mention it; FEX README does not either **[S: not covered]**. Cases: x86 guest relies on coherent I-cache, AArch64 host requires cache maintenance plus invalidating translated blocks. Needs write-protect or page-hash of translated pages, so the kernel must allow the translator to make memory W^X-toggled cheaply (`mprotect`, `mmap` PROT_EXEC; present in subset?) **[I]**. Guest JITs (JavaScript, Wine) are the stress cases; test with a tiny self-patching program per stage.

**ELF loader hooks.** Needed **[I]**: e_machine check with a table of handlers; honor PT_INTERP of the guest (guest rootfs, e.g. under `/compat/<arch>`, matching the `/compat` directory in ARCHITECTURE.md [S]); AT_EXECFD/`O` flag path so the translator reads the binary; guest `argv[0]` preservation (`P`); a guest sysroot lookup for dynamic loading (FEX needs an x86-64 RootFS and box64 needs host 64-bit libraries, and box64 wraps native libc/OpenGL/SDL [S]). Native library forwarding (relevant mainly to Part B; FEX forwards "OpenGL or Vulkan" calls to host libs [S]) matters for the Gaming edition but is out of kernel scope.

**Isolation layer (T013).** The loader hook and personality code must sit behind the arch contract, never in portable code naming registers **[I]**: new contract items would be `ax_arch_set_user_tls`, user-frame build for signals per guest arch, a syscall-entry abstraction (x86 `syscall`, AArch64 `svc`, i686 `int 0x80`/`sysenter`), and the TSO-mode switch. Keeping the translator interface as "guest personality" objects (loader, syscall table, signal frame) keeps arch specifics inside `kernel/arch/<host>/` and the personality tables **[I]**. Dependency: T013 is CLAIMED by L14 and its design is not merged, so these are requests to L14 through L15, not settled interfaces.

## 4. Staged plan (AArch64 guests on x86-64)

| Stage | Deliverable | Measure | Exit |
|---|---|---|---|
| 0 | Host-only study: run qemu-user on Mother for static AArch64 guests; record syscall mix of a musl hello and a small tool built for AArch64 | strace-style counts, per-syscall translation cost, guest vs native runtime | baseline table (FUTURE DELIVERABLE, not a result; none exists yet) |
| 1 | Axiovarn: ELF e_machine detection, clean refusal (ENOEXEC) for foreign binaries | boot test in QEMU with serial log | foreign exec fails predictably, no crash |
| 2 | Registry + exec to a registered interpreter (M1), same-arch test interpreter first | exec latency, argv/auxv correctness, `O`/`P` semantics | test passes in QEMU |
| 3 | QEMU user mode (W05's only candidate for this pair) running a static guest | syscalls not implemented (ENOSYS log), startup time | static hello and a small tool work |
| 4 | Dynamic guest + guest sysroot, threads, signals | thread/futex stress, signal delivery tests | no hangs in 1000-run loop |
| 5 | Memory ordering and SMC | TSO litmus tests (message passing), self-patch test, cost of each ordering option | correctness first, then speed |
| 6 | Decide on personality/kernel assists (M3) from stage 0..5 numbers | % time in syscall path vs translation | written decision for JJ/Atlas |

Every test runs in QEMU with serial log; no claim of correctness without the test having run.

## 5. Risks (Part A)

- Licensing: QEMU is GPL v2 [S]; shipping it as a separate userspace program is fine, linking it into the kernel is not **[I]**. Check docs/LICENSING.md before choosing.
- Dependencies on unfinished work: syscall layer (T008), threads, mmap/mprotect, VFS, procfs for the registry. Stages 2+ cannot run until they exist **[I]**.
- Fit unverified: W05 could not confirm QEMU user mode for this pair beyond the general multi-ISA claim; Stage 0 and 3 are where that gets tested **[I]**.
- Security: a registered interpreter runs with the binary's credentials if `C`-style semantics are used; wrong handling is a privilege escalation path **[I]**.
- Performance claims: none are made here. Numbers from FEX/box64 (e.g. box64 "5-10x faster than the interpreter alone" [S]) are vendor claims, unverified by me.
- Gaps in my reading: FEX syscall/SMC internals, Rosetta, Wine/WoW64 and ARM64EC style hybrid models were not read.

# Part B. Future AArch64 port: x86 guests on an AArch64 host (deferred)

Deferred until an AArch64 port exists; none of it can be run now **[I]**. Per W05's matrix the source-covered, permissively licensed options are FEX-Emu (x86 and x86-64, MIT) and Box64 (x86-64, MIT; Box86/Box32 for 32-bit) **[S, per W05]**. FEX needs ARMv8.0-a with FEAT_FP and FEAT_CRC32 and an x86-64 RootFS; Box64 uses host 64-bit libraries and wraps native libc/OpenGL/SDL **[S]**. The Part A mechanism (M1/M3), loader hooks and T013 contract items carry over; the extra work is memory ordering (section 3: TSO on weaker hardware) and library forwarding for games. Reasons to revisit: x86 Windows apps via Wine on AArch64 would then need translation. Not read: Rosetta page (empty fetch), FEX syscall and self-modifying-code internals, WoW64/ARM64EC style models. Vendor speed claims (box64 "5-10x faster than the interpreter alone" [S]) are unverified.

## 6. Questions for L15

1. Does L14's T013 contract get a syscall-entry and user-frame abstraction (section 3)? 
2. Translator candidate: Part A names QEMU user mode (only surveyed candidate, fit unverified per W05); Part B is deferred. Open gaps per W05: i686 host row "not considered". Is Stage 0/3 verification of QEMU user mode for AArch64 guests acceptable as the first task?
3. Where should the binfmt registry live (procfs-like file) given T009 status?

## Sources (all read 2026-11-28)
- https://docs.kernel.org/admin-guide/binfmt-misc.html (page shows 7.4.0-rc4)
- https://github.com/FEX-Emu/FEX README (no version shown)
- https://github.com/ptitSeb/box64 README (no version shown)
- https://www.qemu.org/docs/master/user/main.html (QEMU 11.1.92 docs)
- Local: docs/ARCHITECTURE.md, TARGET.md, SYSCALL-ABI.md on main; `agent/L14-W05:docs/arch-isolation-design.md`; host qemu-user 11.1.2, `/proc/sys/fs/binfmt_misc/qemu-aarch64`.
