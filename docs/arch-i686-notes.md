<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# i686 notes for the architecture isolation layer (T013)

Author: L14-W08. Status: DESIGN ONLY, no code written. Feeds W05's design.
Audience: L14, W05 to W09. Target per docs/TARGET.md: x86-64 primary, i686 eventually.

Evidence labels: **[verified]** = checked on Mother in this session (local limine docs,
qemu-system-i386 11.1.2 run). **[knowledge]** = from the Intel SDM / specs as I know them, not
re-checked here; confirm against the SDM before coding. **[open]** = decision needed.

## 1. Boot

- Axiovarn's current boot path is the Limine protocol (kernel/arch/x86_64/boot.c, vendored
  kernel/include/ax/limine.h, base revision 3). Installed Limine is 12.9.4 [verified, `pacman -Q`].
- **Limine IA-32 question, evidence from the repo and local docs (no downloads):**
  - For: the vendored header mentions `__i386__`/`_M_IX86` only in the `limine_mp_info` ifdef, and
    defines `LIMINE_FIRMWARE_TYPE_EFI32` [verified]. Neither says a 32-bit kernel is supported;
    they say the loader may run on 32-bit firmware and the header may be compiled on i386.
  - Against: the paging-mode request defines only `X86_64_4LVL/5LVL`, AArch64, LoongArch
    (no 32-bit x86 mode) [verified]. The header has no description of entry CPU state at all, and
    `LIMINE_PTR(T)` expands to a native pointer, but every response field next to it is a
    `uint64_t`; on a 4-byte-pointer build the struct layouts would not match what a 64-bit
    loader writes unless `LIMINE_NO_POINTERS` is defined and pointers are read as `uint64_t`
    [verified in header, inference about loader]. The HHDM and MP requests only make sense for a
    long-mode kernel.
  - Local CONFIG.md (macro `ARCH`): "In the case of IA-32, BIOS or UEFI, the macro will always
    expand to `x86-64` if the 64-bit extensions are available, else `ia-32`", and the IA-32
    *binary* reports `ia-32` regardless [verified, CONFIG.md lines 486 to 495]. That reads as: the
    IA-32 Limine binary is a loader for 32-bit firmware that normally then boots an x86-64 kernel.
  - The only 32-bit-kernel protocols in CONFIG.md's list are `multiboot1`/`multiboot2` (plus
    `linux`, `efi`, `bios` chainload) [verified].
  - **Settled by the spec (added after L06 vendored PROTOCOL.md, agent/L06 a3a134f,
    pinned 877c2d4c, sha256 3e702cd9...8f68, hash re-computed by me: matches).** I read the lines
    L14 cited: the ABI list names only x86-64, aarch64, riscv64, loongarch64 (lines 105 to 109);
    `IA-32`/`i686`/`i386` never appear (only "32-bit" for the SMBIOS entry point, line 1726, and
    the 32-bit GDT descriptors, 510 to 511); x86 entry state is 64-bit: `CS=0x28`, PG, PAE, LME and
    LMA enabled (lines ~493 to 523); executable segments are mapped in the higher half at or above
    `0xffffffff80000000` (line ~336), impossible in a 32-bit address space. The 16/32-bit GDT entries
    are extra descriptors for the kernel's own use, not 32-bit entry. **So per the spec the
    Limine protocol cannot start an IA-32 kernel; i686 boots via Multiboot2.** This agrees with my
    scratch test in section 12 (installed Limine 12.9.4 rejected a 32-bit ELF).
  - Still unknown: whether a 64-bit kernel on IA32 UEFI firmware works in practice (irrelevant to
    i686 kernels, relevant to old tablets running the x86-64 build).
- `limine.conf` for an i686 entry would use `protocol: multiboot2` with `path:` and optional
  `module_path:` [verified, CONFIG.md]. L06 owns the boot protocol; they must agree.
- Multiboot2 entry state [knowledge]: 32-bit protected mode, paging off, interrupts off,
  EAX=0x36d76289, EBX=physical address of the info structure, flat segments. The kernel needs a
  small identity-mapped 32-bit entry stub, then enables paging and jumps to its higher-half link
  address. The memory map comes from the MB2 tag, not from a Limine request. The isolation
  layer should therefore expose `arch_boot_info -> struct ax_bootinfo` (memmap, framebuffer,
  cmdline, modules, ACPI RSDP), which each arch fills in from its own protocol. This is the
  boundary the common kernel must not cross.
- IA-32 UEFI: modules must fit below 4 GiB [verified, USAGE.md]. Real 32-bit UEFI firmware is
  rare (some old Atom tablets). QEMU's OVMF here is x64 only: `/usr/share/edk2/ia32` does not
  exist [verified]. So **in QEMU the i686 kernel is tested via legacy BIOS (SeaBIOS) boot**;
  IA-32 UEFI cannot be tested on Mother without sourcing an IA32 OVMF build. **[open]**
- Legacy BIOS is already a stated eventual goal (ARCHITECTURE.md). The Limine BIOS path is
  therefore the primary i686 test path. ISO recipe is in Limine's USAGE.md (xorriso with
  `limine-bios-cd.bin`, then `limine bios-install`) [verified]. Hybrid BIOS/UEFI ISO works for
  the x86-64 build too, so one ISO recipe can serve both.
- A 32-bit kernel could also be started from an x86-64 CPU's 32-bit mode; `qemu-system-i386`
  models a 32-bit-only CPU unless `-cpu max`/`qemu64` is used, so test both.

## 2. Paging

| | i686 non-PAE | i686 PAE | x86-64 |
|---|---|---|---|
| Levels | 2 (PD, PT) | 3 (PDPT, PD, PT) | 4 or 5 |
| Entry size | 4 bytes | 8 bytes | 8 bytes |
| Page sizes | 4 KiB, 4 MiB (PSE) | 4 KiB, 2 MiB | 4 KiB, 2 MiB, 1 GiB |
| Physical address | 32 bits (36 with PSE-36, rare) | up to 52 (CPUs commonly 36 to 40) | up to 52 |
| NX bit | none | yes, bit 63, needs EFER.NXE | yes |

[knowledge] for the table. Design consequences:

1. **NX requires PAE.** A kernel that wants W^X (a reasonable Axiovarn security default, owner
   may still change it per PHILOSOPHY.md) must use PAE on i686. Recommendation: **PAE is the
   only supported i686 paging mode**, non-PAE is not built. This halves the number of page
   table formats the isolation layer must handle (PAE and long mode share the 8-byte entry
   layout; only the root depth differs).
2. CPUs without PAE or NX (Pentium, early Pentium M) become unsupported. Check at boot with
   CPUID leaf 1 EDX bit 6 (PAE) and leaf 0x80000001 EDX bit 20 (NX); print an explicit message
   on serial and halt, never fall back silently. **[open]** whether JJ wants to accept that
   floor (it matches roughly Pentium Pro/Pentium 4 and newer; Pentium M 'Banias' lacks it).
3. Isolation-layer API should be expressed in terms of `arch_pt_map(as, va, pa, flags)` with
   generic flags (R, W, X, USER, GLOBAL, NOCACHE, WRITECOMBINE), not x86 bit names. The PMM
   (T005, L04) must use `phys_addr_t` of 64 bits on all arches even on i686, because PAE
   physical addresses exceed 32 bits. Suggest `typedef uint64_t paddr_t` in
   kernel/include/ax/types.h; `uintptr_t`/`size_t` stay native width.
4. PAE has only 4 PDPT entries, loaded by CR3 and cached by the CPU. The PDPT must be 32-byte
   aligned and below 4 GiB physical. Recursive mapping is awkward; plan a temporary
   per-CPU mapping window (kmap) for page table edits instead of relying on a recursive entry
   (this also works on x86-64 and AArch64, so it is the portable choice).
5. TLB: `invlpg` for single pages, CR3 reload for full flush; PCID does not exist on i686 CPUs.
   Global pages need CR4.PGE.

## 3. Address space limits

- Virtual: 4 GiB total. Usual split gives user 3 GiB and kernel 1 GiB (Linux-style 3G/1G), or
  2G/2G. The kernel cannot permanently map all RAM, so on machines with more than about
  896 MiB the kernel needs "highmem": RAM above the direct-map window is only reachable
  through temporary mappings (kmap). This is the main structural difference from x86-64, where
  all RAM is direct-mapped by the HHDM.
- Consequence for the common kernel: **no common code may assume a direct map exists**. Use
  `arch_phys_to_virt()` only for memory flagged "direct-mappable", and `kmap/kunmap` for the
  rest. On x86-64 and AArch64 kmap is a no-op macro. This should be an explicit rule in W05's
  design because T005 (PMM) is being written now with x86-64 assumptions (HHDM offset).
- Physical: up to 64 GiB addressable with 36-bit PAE on most CPUs; with 8-byte entries up to
  52 bits architecturally [knowledge].
- `sizeof(long) == sizeof(void*) == 4` (ILP32). The isolation layer and common code must use
  fixed-width types for anything that crosses disk, network or the syscall ABI. `time_t` must
  be 64 bits from the start (year 2038). `off_t` 64 bits.
- A 32-bit process on x86-64 (the Linux-compat "compat" mode) is a separate matter from native
  i686 kernel; it relates to T014 and is out of scope here, but it shares the i386 syscall ABI
  described below.

## 4. Interrupt controllers

- Legacy 8259 PIC: present on every PC, including QEMU `pc`/`q35`. Must be remapped away from
  vectors 0 to 31 (typically to 0x20/0x28) and then masked if the APIC is used. Needed early on
  i686 because pre-Pentium CPUs and some VMs lack a usable APIC.
- Local APIC and IO-APIC: discovered via ACPI MADT, with CPUID leaf 1 EDX bit 9 as the first
  check; LAPIC default base 0xFEE00000 (MSR IA32_APIC_BASE) [knowledge]. On i686 the MMIO
  region must be mapped uncached into the kernel window, which costs address space (one more
  reason for the 1 GiB kernel budget). x2APIC (MSR access) is generally absent on i686-class
  CPUs, use xAPIC MMIO.
- Timer: PIT (8254) as a calibration reference; LAPIC timer for the tick; TSC exists on
  Pentium and later but may be unreliable, so the isolation layer should provide
  `arch_timer_*` and `arch_clock_ns()` and never expose raw rdtsc to common code.
- Suggested layering: common `irq_controller` ops table (`mask`, `unmask`, `eoi`, `route`),
  with `pic8259`, `lapic`, `ioapic` implementations shared between i686 and x86-64 under
  `kernel/arch/x86_common/` **[open]**: a shared x86 directory avoids duplicating the PIC and
  APIC code. L04 owns IDT/APIC (T006); I propose this to them through L14, not by editing
  `kernel/arch/x86_64`.
- IDT gate format differs: 8-byte gates on i686, 16-byte on x86-64. Exception frame layout
  differs too: i686 pushes SS:ESP only on privilege change, x86-64 always pushes SS:RSP.
  The isolation layer should define `struct arch_trapframe` per arch and common code touches it
  only through accessors (`tf_pc`, `tf_sp`, `tf_set_retval`, `tf_arg(n)`).

## 5. Syscall entry differences

- x86-64 uses `syscall`/`sysret` (MSRs STAR, LSTAR, SFMASK) [knowledge]. i686 has three options:
  1. `int 0x80`: software interrupt, always available, slowest. Linux i386 ABI uses it.
  2. `sysenter`/`sysexit` (Pentium II and newer; MSRs IA32_SYSENTER_CS/ESP/EIP): fast, but
     return address and stack must be passed via registers (ECX = user ESP, EDX = user EIP),
     and the kernel cannot return to an arbitrary EIP safely without care.
  3. `syscall`/`sysret` in 32-bit mode: only on some AMD CPUs, not portable. Do not use.
- Recommendation: implement `int 0x80` first (simple, testable, also works under every QEMU
  CPU model), add `sysenter` later behind a vDSO-style stub page so user code does not hardcode
  the instruction. This is the same plan Linux converged on.
- Argument registers (proposal, matches the common i386 convention, **[open]** for L05 who owns
  the syscall ABI in T010): number in EAX; args in EBX, ECX, EDX, ESI, EDI, EBP; return in EAX.
  Only 6 register args, and 64-bit arguments (offsets, sizes) take two registers. The
  syscall table definition must therefore be written so 64-bit args are split by a per-arch
  wrapper, not by the syscall implementations. Error returns: negative errno in EAX range.
- Linux i386 compat (T014): if Axiovarn wants Linux syscall numbers on i686, they differ from
  the x86-64 numbering (e.g. `write` is 4 on i386, 1 on x86-64) [knowledge]. The syscall number
  table must therefore be per-arch data.
- TLS: i686 uses a GDT descriptor and %gs (or %fs) for thread-local storage; x86-64 uses
  FS_BASE/GS_BASE MSRs. `arch_thread_set_tls(addr)` hides this. musl (T010) already supports
  i386 and uses `set_thread_area`-style setup [knowledge].
- Kernel stack switch on privilege change comes from the TSS (ESP0/SS0) on i686, same idea as
  RSP0 on x86-64, but there is no IST, so double-fault handling needs a task gate or a dedicated
  stack reached by a task-gate TSS. A kernel stack overflow on i686 is thus harder to catch.

## 6. Atomics and 64-bit values

- i686 has `lock cmpxchg8b` (CPUID leaf 1 EDX bit 8, Pentium and later) for 64-bit atomic
  compare-and-swap, which also serves for 64-bit atomic load/store/add via CAS loops.
  `cmpxchg16b` does not exist on i686; the x86-64 double-width CAS is a different thing.
- Plain 64-bit loads and stores on i686 compile to two 32-bit operations and are NOT atomic.
  Any 64-bit counter or timestamp shared between CPU/IRQ context must use `atomic64_t` helpers
  (cmpxchg8b loop, or SSE/x87 8-byte moves if aligned, only when FPU state is saved).
- Therefore the common `atomic64_*` API in the isolation layer must exist, with the generic
  fallback implemented as a spinlock-protected variable on arches without native support. On
  x86-64 and AArch64 it is a direct instruction. The scheduler, time and statistics code must use
  it for 64-bit shared fields.
- 64-bit division: 32-bit GCC emits calls to `__udivdi3`, `__divdi3`, `__umoddi3` and friends,
  which libgcc provides but a freestanding kernel may not link. Either link libgcc
  (acceptable licence-wise: GCC runtime exception) or provide original implementations in
  `kernel/lib/`; this matters for `ax/time.h` conversions. **[open]** which one.
- Memory ordering is the same TSO model as x86-64, so the barrier macros can be shared.
- Minimum CPU baseline implied by this section: i586 with CMPXCHG8B, TSC, PAE, NX. Name the
  compiler target `-march=i686` (plus `-mtune=generic`), not `-march=i386`.

## 7. Toolchain and build notes

- Freestanding 32-bit build: the project compiler is clang (`CC ?= clang`, kernel/Makefile.inc),
  so use `--target=i686-unknown-none-elf -ffreestanding -fno-pic -fno-stack-protector -mno-sse
  -mno-mmx -mno-80387`; see section 10, rows 10 and 11. Link with `kernel/arch/i686/linker.ld`
  (higher half at `0xC0000000` for a 3G/1G split) using `ld.lld`.
- Makefile integration: L02 owns the top-level Makefile. Kconfig should define `ARCH`
  (`x86_64`, `i686`, `aarch64`) and each `kernel/arch/<arch>/Makefile.inc` supplies
  `ARCH_CFLAGS`, `ARCH_LDFLAGS`, entry object list. I have not tested a 32-bit build. Whether
  clang's i686 backend and `ld.lld` 32-bit ELF output work on Mother is not checked.

## 8. QEMU invocation (qemu-system-i386)

Tested here: QEMU 11.1.2 starts with the flags below and no display, and runs until killed
[verified with a 5 s `timeout` and `-S` (paused), so this proves the flags parse and the VM
creates, not that any kernel boots; no kernel exists for i686 yet]. Scratch dir was
`~/.cache/axiovarn/L14-W08/`.

```sh
qemu-system-i386 \
  -machine pc -cpu qemu32 -m 256 \
  -display none -nodefaults \
  -serial file:serial.log -monitor none \
  -no-reboot -no-shutdown \
  -cdrom build/axiovarn-i686.iso -boot d
```

Notes:
- `-display none` is mandatory per L14. For interactive serial use `-serial stdio` instead of the
  file, which is how the L08 harness should capture the `AXV-TEST` markers (DECISIONS.md).
- `-nodefaults` removes the default VGA and serial devices; add `-vga none` if a device is
  re-added. If a framebuffer test is needed, use `-device VGA` with `-display none`; the
  device still renders in memory.
- `-no-reboot` turns a triple fault into a QEMU exit instead of a silent reboot loop, which is
  useful for catching early boot bugs.
- Test matrix (all `-display none`, BIOS boot): `-cpu qemu32` (no PAE/NX, expect the explicit
  "unsupported CPU" halt from section 2), `-cpu pentium3`, `-cpu coreduo`, `-cpu n270` (Atom,
  32-bit era), `-cpu max`. These names exist [verified via `-cpu help`]. Also run `-machine q35`
  and `-machine isapc` (no APIC on isapc is not guaranteed; check) to cover PIC-only paths.
- Use `-m 128`, `-m 1024` and `-m 4096` to exercise the highmem path (anything above about
  896 MiB) and PAE addresses above 4 GiB (`-m 8192` or more).
- KVM: `-enable-kvm` with `qemu-system-i386` only works if the host CPU supports it for a 32-bit
  guest, which modern x86-64 KVM does. Not tested yet.
- Do not attach any host block device. Use image files in the scratch dir only.

## 9. Open questions (relay via L14)

1. L06: spec (PROTOCOL.md) and my probe both say i686 must use Multiboot2 (sections 1 and 12). Confirm, and say who
   owns the 32-bit entry stub.
2. L05: syscall ABI register convention for i686, and whether the number table is per arch.
3. L04/T005: `paddr_t` must be 64-bit everywhere, and common code cannot assume a direct map.
4. JJ (via Archie): is PAE+NX required (dropping Pentium M and older) acceptable as the i686
   floor?
5. Testing IA-32 UEFI needs an IA32 OVMF build, which Mother does not have. Legacy BIOS only
   for now.
6. Shared x86 code directory, `kernel/arch/x86_common/`, for PIC, APIC, PCI and port I/O.

## 10. i686 consequences per finding of docs/arch-leak-survey.md (W06, 9d11f63)

Design text only. Numbers are W06's finding numbers.

| # | i686 consequence |
|---|---|
| 1 `cli` in panic.c | Same mnemonic on i686, so `arch_irq_disable()` can share one x86 inline in a common x86 header. Safe on both. |
| 2 `hlt` in panic loop | Same. Needs `cli; hlt` in a loop; `hlt` with interrupts enabled wakes on every IRQ. Common x86 implementation. On i686 under QEMU, a halted CPU still counts as running for `-no-reboot` exit tests: the harness needs a debug-exit device (`isa-debug-exit`) or a serial marker, not VM halt. |
| 3 `hlt` idle in kmain | Same instruction. i686 idle should do `sti; hlt` as one sequence (the one-instruction interrupt shadow after `sti` avoids a lost-wakeup race). Put that in `arch_cpu_idle()`, not in common code. |
| 4 serial = port 0x3F8 | i686 also uses port I/O (`in`/`out` same as x86-64), so the shared 16550 driver with port accessor works unchanged. One i686 point: 32-bit `in`/`out` encode identically, no REX needed. AArch64 needs the MMIO accessor. Suggest the shared driver live in the common x86 directory (section 4) and be picked by the arch Makefile fragment. |
| 5 core reads Limine structs | Strongest i686 argument for the `ax/bootinfo.h` abstraction. i686 boots with Multiboot2 (section 1), whose info tags are 32-bit physical pointers; Limine's are 64-bit with HHDM. `struct boot_fb.addr` must be `u64` physical (framebuffers may sit above 4 GiB with PAE; MB2 reports 64-bit address). With paging on, the loader's info structure must be copied or mapped before the entry stub's identity map is dropped. |
| 6 limine.h location | Do not include `ax/limine.h` in i686 builds at all: its struct layout assumes 64-bit pointers (see section 1). Moving it under `kernel/boot/limine/` and building that directory only for the Limine-based arches is also what keeps i686 compiling. Add `kernel/boot/multiboot2/` for the other arm. |
| 7 boot.c split | i686 `_start` is a 32-bit entry stub in assembly (own file, 32-bit instructions, cannot share C with x86-64 until paging is on). Shared `kernel/boot/limine.c` fits the plan; i686 gets `kernel/boot/multiboot2.c` implementing the same `boot_*` functions. Both fill `struct ax_bootinfo`. |
| 8 types.h usize/uintptr = u64 | Wrong on i686: `uintptr` and `usize` must be 32-bit there. Use `__UINTPTR_TYPE__`, `__SIZE_TYPE__`, `__PTRDIFF_TYPE__` as W06 proposes. Keep `u64` for anything physical (`paddr_t`, section 2) and for file offsets. Check callers that cast pointers to `u64` and back: on ILP32 a pointer to `u64` cast needs `(u64)(uintptr)` to avoid sign-extension and `-Wpointer-to-int-cast` noise. printk `%p`: width `sizeof(void*)*2` (8 digits on i686). `printk.c` `%lx` takes `unsigned long` (32-bit on i686), so callers passing `u64` with `%lx` break silently; need `%llx` or a `%z` size modifier, and a `-Wformat` check on printk (`__attribute__((format(printf,...)))`). Also `(u64)va_arg(ap, long)` for signed values sign-extends correctly, but `v = -v` for `d` relies on `u64` negation, fine. |
| 9 KLINKER hardcoded | Per-arch `kernel/arch/i686/linker.ld`: 32-bit ELF (`elf32-i386`), kernel at `0xC0000000` (higher half, 3G/1G) or a chosen split; `-z max-page-size=0x1000` same. No `-mcmodel=kernel` equivalent needed. |
| 10 KTARGET | `i686-unknown-none-elf` for clang (with `-march=i686` or `--target=i686-unknown-none-elf -mcpu=pentium4` as a floor; CMPXCHG8B, TSC, PAE implied by section 6). Clang is the project compiler (`CC ?= clang`) [verified, Makefile.inc]. Not checked that clang's i686 backend and `ld.lld -m elf_i386` are installed on Mother. |
| 11 CFLAGS | For i686: drop `-mno-red-zone` (no red zone in the 32-bit ABI; harmless but x86-64 only meaning) and `-mcmodel=kernel` (clang rejects it for 32-bit targets: needs verifying on Mother, not run). Keep `-mno-sse -mno-mmx -mno-80387`. Add `-mno-sse` carefully: with `-mno-sse` and no x87, `double`/`float` in kernel code is an error, same as today. 64-bit division and shifts emit `__udivdi3`, `__ashldi3` etc. calls (section 6): the build will fail to link until `kernel/lib/` supplies them or compiler-rt builtins are linked. This is a new i686-only link failure to expect on first build. |
| 12 KSRC `find` | Excluding other arch dirs matters more for i686, because `kernel/arch/x86_64/*.c` contains 64-bit-only asm and would fail to compile with the i686 target; a stale glob breaks the i686 build outright. |
| 13 `ax/arch.h` and per-arch include dir | Fine. For i686 add `arch_trapframe` accessors, `arch_pt_*`, `kmap` (sections 2 to 5). Shared x86 inline wrappers (cli, sti, hlt, in/out, rdtsc guarded by CPUID) could live in a common x86 include dir used by both x86 arches. |

Additional i686 leaks not in W06's table, expected when T005/T006/T008 land: PMM using the HHDM
offset as a global (section 3), `u64` page-table entry casts to pointers, `long` assumed 64-bit
(LP64 vs ILP32 and `time_t`), struct layout of anything crossing the syscall boundary (use
fixed-width types).

## 12. Scratch test: Limine protocol vs Multiboot2 for a 32-bit kernel (RAN)

Run by L14-W08 on Mother, 2026-11-28, as requested by L14. Everything below **ran**; results are
copied from the logs in `~/.cache/axiovarn/L14-W08/<tmpdir>/` (`build.log`, `run1.log`,
`serial_mb2.log`, `serial_lim.log`, `logs_*.mk`). Sources: `docs/arch-i686-probe/`.
Only installed files were used (`/usr/bin/limine`, `/usr/share/limine/limine-bios*.{sys,bin}`,
xorriso, clang 23.1.3, ld.lld). No downloads, no sudo, image files only, no host disk device.

Probe kernels (each ~20 lines, prints one line to COM1 `0x3f8` and halts):
- `mb2.c`: Multiboot2 header, 32-bit `_start`, prints `MB2-REACHED magic=<eax>`.
- `lim.c`: Limine base revision 3 + firmware-type request (with `LIMINE_NO_POINTERS` so the
  request layout matches a 64-bit loader), prints `LIMINE32-REACHED`.

Toolchain check (**ran, works**):
```sh
clang --target=i686-unknown-none-elf -ffreestanding -fno-pic -fno-pie -fno-stack-protector \
  -mno-sse -mno-mmx -mno-80387 -O2 -I kernel/include/ax -c mb2.c -o mb2.o      # same for lim.c
ld.lld -m elf_i386 -nostdlib -static -z max-page-size=0x1000 -T link.ld mb2.o -o mb2.elf
file *.elf   ->  ELF 32-bit LSB executable, Intel i386 (both)
```
So clang's i686 backend and `ld.lld -m elf_i386` work on Mother. Not tested: `-mcmodel=kernel`
rejection on i686, 64-bit division helpers, a higher-half link.

ISO and boot (**ran**), once per protocol (`proto` = `multiboot2` or `limine`):
```sh
# limine.conf: "timeout: 0 / serial: yes / /test / protocol: $proto / path: boot():/boot/kernel.elf"
xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 \
  -boot-info-table iso_$n -o $n.iso
limine bios-install $n.iso          # FAILED rc=1: "valid MBR or GPT" needed. Not used; see below.
timeout 20 qemu-system-i386 -machine pc -cpu max -m 256 -display none -nodefaults \
  -serial file:serial_$n.log -monitor none -no-reboot -cdrom $n.iso -boot d
```
`limine bios-install` refused the plain El Torito ISO (no MBR/GPT), so the ISOs are El Torito
BIOS CD images only. They booted anyway through `limine-bios-cd.bin`, so this does not affect the
result. A hybrid ISO would need extra xorriso options (`-isohybrid-mbr`); not tried.
QEMU exit code 124 in both runs is `timeout` ending a halted VM with SIGTERM (no core dump).

Results (**verbatim serial output**):

| protocol | serial output |
|---|---|
| `multiboot2` | `multiboot2: Loading executable \`boot():/boot/kernel.elf\`...` then `MB2-REACHED magic=36d76289` |
| `limine` | `limine: Loading executable ...` then `PANIC: elf: Not an x86-64 ELF file.` (trace in `elf64_validate` via `limine_load`) |

Conclusions:
1. **Settled for Limine 12.9.4 (installed here), BIOS boot, `-cpu max`:** the `limine` protocol
   rejects a 32-bit ELF. An i686 kernel cannot use it, so i686 uses Multiboot2.
2. Multiboot2 delivers a 32-bit kernel with EAX = `0x36d76289`, as section 1 assumed (the
   magic was observed, the rest of the entry state was not inspected).
3. **Not tested:** IA-32 UEFI (no IA32 OVMF on Mother), Multiboot1, hybrid BIOS/UEFI ISO,
   physical-memory map tags, framebuffer tags, any later Limine version, `-cpu qemu32/pentium3`.
4. The spec (section 1) settles the protocol question in general; this test adds evidence about
   the installed 12.9.4 behaviour only.

## 13. What I did not do

No production kernel code and no edits under `kernel/arch/x86_64`. The only code run is the two ~20-line probes of section 12. Hardware
claims marked [knowledge] come from memory of the Intel SDM and are unchecked.
