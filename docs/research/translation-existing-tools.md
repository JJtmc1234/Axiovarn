<!-- SPDX-License-Identifier: MIT -->
# T019 research: existing binary translators and compatibility layers

Author: L15-W05. Date read: 2026-11-28. Research notes only; no kernel code. Scope: survey of existing x86-on-other-ISA translators and what each demands of the host kernel, as input to Axiovarn's cross architecture translation plan (T019, P4).

**Framing (direction decided by Archie via L15, 2026-11-28).** The project goal is Windows apps via Wine on x86-64 first, so the primary case is an x86-64 host. Wine runs x86 Windows apps natively on x86-64, so no ISA translation is needed for that [I]. The translation case that remains on an x86-64 host is AArch64 guests, where QEMU user mode is the only surveyed candidate [I]. FEX and Box64 (AArch64 host, x86 guests) are relevant to the future AArch64 port, not the primary case.

**Evidence labels.** `[S]` sourced: I read the primary page or file named in the Sources section. `[S2]` sourced from a secondary page (search-result summary, news article) that I did not verify against a primary one. `[I]` inferred: my reasoning or general background knowledge, not checked in this session. `[T]` tested: I ran it. **Nothing here is `[T]`**: no tool was built or run for this note, so every claim is unverified in practice. Vendor performance numbers are marked "vendor claim".

## 1. Summary table

| Tool | Direction | Approach | License | Maturity (as read) |
|---|---|---|---|---|
| QEMU user mode | Many ISAs, Linux guests | JIT (TCG), interpreter fallback (TCI) | GPL-2.0 overall, TCG mostly BSD/MIT [S] | Decades old, widely used for cross-build and debug [S2] |
| FEX-Emu | x86/x86-64 on ARM64 Linux | JIT, optional code cache | MIT [S] | Active; latest release FEX-2611.1, 2026-11-11 [S] |
| Box64 / Box86 / Box32 | x86-64 (x86) on Arm, RISC-V, LoongArch Linux | Dynarec (JIT) plus interpreter; wraps host libraries | MIT [S] | Active; latest release v0.4.4, 2026-08-02 [S]. Box32 "experimental but pretty stable" [S] |
| Rosetta 2 | x86-64 on Apple silicon (macOS, Linux VMs) | AOT plus JIT [S2] | Proprietary [I] (no licence text read) | Shipping since 2020; Apple says it stays through macOS 27, then only a subset for old games [S] |
| Wine | Windows API on Unix | API reimplementation, not translation | LGPL-2.1-or-later [S] | Mature; ISA translation comes from a separate layer (FEX, Box64) [S2] |
| Windows on Arm (Prism, CHPE, Arm64EC) | x86 and x64 Windows apps on Arm64 Windows | JIT with persistent cache [S] | Proprietary [I] | Prism ships in Windows 11 24H2 and later [S] |

## 2. Per-tool notes

### 2.1 QEMU user mode
- **Approach.** Translates guest code through TCG, a machine-independent IR; falls back to the slow TCG interpreter where no JIT backend exists [S2]. Runs a foreign-ISA Linux process directly, without a guest kernel [S].
- **Host kernel needs.**
  - Syscalls: a generic translator adjusts endianness and 32/64-bit parameters, then calls the equivalent host syscall; device `ioctl()`s are adjusted the same way [S].
  - Signals: relies on the host kernel for most signal syscalls (masks); real-time signals supported [S].
  - Threads: each guest thread becomes a real host thread via `clone`, but flags are limited to those libc uses, so namespace flags are unsupported [S].
  - Memory model: the docs say differences between host and guest memory models "can cause issues" for software that assumes a model [S]. It has no hardware-TSO path in what I read [I].
  - Launching: `binfmt_misc` registers QEMU as interpreter for foreign ELF files [S2].
- **License.** Whole emulator GPL-2.0; TCG "mostly BSD or MIT" with per-file exceptions; `linux-user/` accepts GPL-2.0-only contributions [S]. GPL means it cannot be linked into a permissively licensed Axiovarn component; running it as a separate program is fine [I].
- **Performance.** No figure read. Generally slower than purpose-built translators [I].

### 2.2 FEX-Emu
- **Approach.** JIT translation of x86 and x86-64 to ARM64; "similar to qemu-user and box64". Experimental code cache reduces stutter [S]. Forwards some API calls (OpenGL, Vulkan) to host libraries [S].
- **Host needs.** ARMv8.0-a or newer with FEAT_FP and FEAT_CRC32. Requires an x86-64 RootFS, since guest libraries are not host libraries [S].
- **Memory model.** Per-app config can skip costly memory-model (TSO) emulation [S]. Release notes report TSO disabled by default on some operations since FEX 2406, user-declared TSO-off regions in FEX 2510, and use of Apple Silicon hardware TSO in the Wine arm64ec/wow64 libraries from FEX 2508 [S2].
- **License.** MIT [S].
- **Performance.** No vendor figures read. One news item cites memcpy going from 2-3 GB/s to 88 GB/s after a TSO-related change in FEX 2404 [S2]; this is a microbenchmark, not general speed.

### 2.3 Box64 / Box86
- **Approach.** Dynarec JIT for Arm, RISC-V and LoongArch; interpreter otherwise. Wraps native host libraries (libc, libm, SDL, OpenGL) instead of translating them [S]. Vendor claim: dynarec is 5-10x faster than its own interpreter [S]. A separate RISC-V evaluation reports about one quarter of native speed [S2]; I did not read that paper.
- **Host needs.** 64-bit host libraries, because Box64 translates x86-64 calls directly; 32-bit guests need Box86 or experimental Box32 [S]. Dynarec uses memory protection and a SIGSEGV handler to manage JIT code [S2]. Consequence for Axiovarn: this depends on a faithful `mprotect` plus signal-delivery path [I], and the test rule "no SEGV in tests" means such a test would need care [I].
- **Cache.** DynaCache stores generated code under `~/.cache/box64`, up to about 2 GB by default [S].
- **License.** MIT [S].

### 2.4 Rosetta 2 (public information only)
- **Approach.** On macOS, ahead-of-time translation at first launch or install, plus JIT for code generated at run time; the system launches the translated executable in place of the original [S]. Apple documents that it translates apps containing JIT compilers [S]. Translation is per process and cannot mix arm64 and x86-64 code in one process [S]. The "deterministic output" property comes from Apple's security guide [S2].
- **Linux VMs.** The Virtualization framework exposes Rosetta to ARM Linux guests: the host shares a directory, the guest mounts it and registers the `rosetta` binary through `binfmt_misc` for x86-64 ELF magic [S]. AOT cache options exist from macOS 14 [S]. From macOS 27 it is built in and needs no install [S]. It cannot boot an x86 Linux distribution, only run x86-64 apps in an ARM guest [S].
- **TSO.** Apple silicon has a hardware TSO mode; the VM runs in it when the Rosetta share is mapped, and Rosetta makes no memory-model guarantees on non-TSO Arm [S2, third-party analysis].
- **License / status.** Proprietary, not redistributable [I]. Apple says general-purpose support ends after macOS 27, leaving a subset for older games [S]. Performance claims: none read.

### 2.5 Wine and its relation to translation
- Wine loads Windows binaries and reimplements the Windows API using Unix equivalents; it is a library plus loader, not a CPU emulator [S]. On a non-x86 host it therefore needs a CPU translator underneath [I]. LGPL-2.1-or-later [S].
- **Hangover** pairs Wine's WoW64 layer with FEX or Box64 so x86 Windows apps run on ARM64 Linux; Hangover 11.0 (Jan 2026) dropped QEMU and is about ten patches on upstream Wine [S2]. Box64 and FEX also publish Wine integration, e.g. Box64's `docs/WINE.md` [S].
- Relevance to Axiovarn: a Windows-app story on a non-x86 port would be Wine (API) plus a translator (ISA), two separate projects [I]. Whether Axiovarn aims at Windows apps at all is a roadmap question for Atlas, not settled here.

### 2.6 Windows on Arm: Prism, CHPE, Arm64EC
- **Approach.** Prism JIT-compiles blocks of x86 instructions into Arm64 with optimizations. A service caches translated blocks per module, so other apps reuse them on first launch [S]. Prism ships in Windows 11 24H2 and adds AVX/AVX2 support [S2]. It is tuned for Snapdragon, and some features need Snapdragon X hardware [S].
- **OS integration.** x86 apps use the WOW64 layer with filesystem and registry redirection. x64 apps have no WOW64: system binaries are Arm64X PE files loadable by both x64 and Arm64 processes. Emulation is user mode only; drivers must be native Arm64 [S].
- **Arm64EC** is an ABI where native Arm64EC code and emulated x64 code coexist in one process with x64-compatible conventions, so plugins can be ported incrementally [S]. **CHPE** binaries are x86-compatible binaries containing native Arm64 code [S2]. I found no primary source on the internal `xtajit` module; not covered.
- **License.** Proprietary [I]. Vendor claim (press, not read in primary): Microsoft says Prism matches Rosetta [S2].

## 3. What the host kernel must provide (cross-tool)

| Need | Who relies on it | Label |
|---|---|---|
| Syscall ABI the guest expects, or a translator for it | QEMU translates syscalls in user space [S]; Rosetta/FEX/Box64 expect a Linux-compatible interface for Linux guests [I] | S / I |
| `binfmt_misc`-style launcher for foreign ELF | QEMU [S2], Rosetta in Linux VMs [S] | S |
| `mmap`/`mprotect` with executable anonymous memory (W^X handling) for JIT | All JITs [I] | I |
| Faithful signal delivery including SIGSEGV with fault address | QEMU signals [S]; Box64 dynarec [S2] | S / S2 |
| Real kernel threads and `clone` | QEMU [S] | S |
| Memory-ordering strategy: software TSO barriers, or hardware TSO bit set per process | FEX [S], Rosetta [S2], Apple hardware TSO [S2] | S / S2 |
| Large reserved virtual address ranges (guest address space at a fixed offset) | QEMU `-B` / reserved-va options mention this [S] | S |
| Persistent per-module code cache storage | Prism [S], Rosetta AOT [S], DynaCache [S], FEX [S] | S |

## 4. Direction matrix (host arch x guest arch)

Built only from what is already cited above; no new research. "Covered" means the primary source names that pair. Blank means no surveyed tool claims it. `[S]` primary, `[I]` inferred.

| Host \ Guest | x86 / x86-64 | AArch64 | i686 as guest |
|---|---|---|---|
| **AArch64** | FEX-Emu (x86 and x86-64, Linux) [S]; Box64 (x86-64) [S], Box86/Box32 for 32-bit [S]; Rosetta 2 (macOS, Linux VMs on Apple silicon) [S]; Prism (Windows) [S]; QEMU user mode [I, general multi-ISA claim only; the page I read lists no x86_64 section: "TODO"] | native | FEX [S]; Box32 experimental [S]; Prism x86 via WOW64 [S] |
| **x86-64** | native | QEMU user mode [I] (docs say it runs processes built for one CPU on another; I did not verify this specific pair); no other surveyed tool | native (x86-64 kernels run i686 natively [I]) |
| **RISC-V (64)** | Box64 dynarec [S]; QEMU [I] | QEMU [I] | Box64 side unclear [not verified] |
| **LoongArch** | Box64 dynarec [S]; QEMU [I] | QEMU [I] | not verified |
| **i686 host** | not considered; QEMU user mode may apply [I], unverified | not considered; QEMU may apply [I], unverified | not considered |

Reading it:
1. For an Axiovarn x86-64 host with AArch64 guests, QEMU user mode (GPL-2.0) is the only surveyed candidate, and its fit is unverified [I].
2. For AArch64 hosts with x86 guests, FEX and Box64 (both MIT) are the primary-source covered, permissively licensed options [S].
3. Wine is not in the matrix: it translates the API, not the ISA [S].
4. AArch64 guest on x86-64 host and the i686 host row (not considered) are the real gaps; filling them is a research task for L15 to scope, not answered here.

## 5. Observations for Axiovarn (inferred, for L15 and Archie to weigh)
1. Linux syscall compatibility (T014) is a prerequisite for any Linux-guest translator: FEX, Box64 and QEMU user mode all assume it [I].
2. The permissively licensed translators (FEX, Box64, both MIT) can be shipped or adapted; QEMU user mode is GPL and Rosetta is proprietary [S/I].
3. x86-64 hosts running AArch64 guests is the more likely Axiovarn direction first, which FEX and Box64 do not cover: both target non-x86 hosts [S]. See the direction matrix in section 4. T019 should state the direction explicitly.
4. If Axiovarn ever supports an ARM host with TSO hardware, an interface to set it per process is a kernel decision to plan early [I].

## 6. Gaps and unverified items
- No tool was built or run, so no behavior or speed is verified.
- Rosetta and Prism internals are from public docs and press only; no reverse-engineering sources were used.
- QEMU user mode `x86_64` guest docs state "TODO" on the page I read [S].
- Not covered: Box86 specifics, Wine licence file contents beyond the header, the EuroSys 2026 Box64 paper, Microsoft's Prism blog post, and FEX release notes (read via news summaries only).

## Sources (all read 2026-11-28)
- QEMU `LICENSE` and `docs/user/main.rst`, github.com/qemu/qemu, master branch [S]; QEMU user-mode docs mirror, people.redhat.com/pbonzini/qemu-test-doc/_build/topics/Linux-User-space-emulator.html [S2]
- FEX `LICENSE` and `Readme.md`, github.com/FEX-Emu/FEX main; release FEX-2611.1, github.com/FEX-Emu/FEX/releases/tag/FEX-2611.1 [S]; Phoronix FEX 2404/2608/2609 coverage, phoronix.com/news/FEX-Emulator-2404 [S2]
- Box64 `LICENSE` and README, github.com/ptitSeb/box64 main; release v0.4.4 [S]; HackMD RISC-V note, hackmd.io/@sysprog/ryZfQVCN1l [S2]
- Wine `LICENSE`, `README.md`, gitlab.winehq.org/wine/wine master [S]; Phoronix Hangover 11.0, phoronix.com/news/hangover-11.0-released [S2]
- Apple: developer.apple.com/documentation/apple-silicon/about-the-rosetta-translation-environment and .../virtualization/running-intel-binaries-in-linux-vms [S]; Apple Platform Security guide, support.apple.com/guide/security/secebb113be1/web [S2]; threedots.ovh/blog/2022/06/quick-look-at-rosetta-on-linux/ [S2]
- Microsoft: learn.microsoft.com/windows/arm/apps-on-arm-x86-emulation and /arm64ec [S]; apps-on-arm-program-compat-troubleshooter [S2]

## Review credit
Upstream verification of the licenses, QEMU licensing wording, direction claims and release dates was done by L15-W15 and reported via L15 on 2026-11-28. Nits from that review (i686 host row, FEX `Readme.md` filename) are fixed.
