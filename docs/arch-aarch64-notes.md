<!-- SPDX-License-Identifier: CC0-1.0 -->
# AArch64 notes for T013 (architecture isolation layer)

Author: L14-W07. Status: DESIGN ONLY, no kernel code written. Input for W05's isolation-layer design.

Legend: **[verified]** = I ran it on Mother (QEMU 11.1.2, edk2 aarch64 firmware, `dtc`). **[spec]** = from the Arm ARM / GIC / Limine specs as I know them, NOT yet checked against the documents or run. Spec items must be confirmed before code depends on them.

## 1. Boot protocol: Limine on AArch64 / UEFI
- AArch64 boots through UEFI only (no BIOS). Limine's AArch64 entry text says "If booted by EFI, boot services are exited" (PROTOCOL.md:629). Firmware on Mother **[verified]**: `/usr/share/AAVMF/AAVMF_CODE.fd` + `AAVMF_VARS.fd`, also `/usr/share/edk2/aarch64/QEMU_EFI.fd`. **[verified]** `ls -l /usr/share/limine/` shows `BOOTAA64.EFI` (331776 bytes) next to BOOTIA32, BOOTLOONGARCH64, BOOTRISCV64 and BOOTX64; an AArch64 UEFI image could be built from the system install, but nobody has booted it (untested). No ISO download needed.
- Same Limine protocol requests as x86-64 (`ax/limine.h`): HHDM, memory map, framebuffer, RSDP, DTB, kernel address. Entry state is now **[verified against PROTOCOL.md]**, see section 12 (lines 578-651). Summary: MMU and caches on, higher half under TTBR1, interrupts masked, 4 KiB granule, stack >= 64 KiB.
- Needs a DTB request: on QEMU virt the DTB is the source of device addresses (see section 6). ACPI also exists on virt with edk2; prefer DTB first, ACPI later. Decision for L14/W05.
- Linker script: separate `kernel/arch/aarch64/linker.ld`. **[verified]** PROTOCOL.md:338-343: executable segments are mapped at or above `0xffffffff80000000`, `PF_X`/`PF_W` are reflected in the page permissions (351-353).

## 2. Exception levels
- Kernel runs at EL1, userspace at EL0. **[verified, corrects my earlier text]** PROTOCOL.md:589-594: below base revision 6 the kernel is always entered at EL1. At revision 6 it is entered at EL2 *with VHE* if the bootloader is at EL2 and VHE exists, otherwise EL1, never EL2 without VHE. So "panic if EL2" is wrong at revision 6; see section 12 for the choice. Early init still reads `CurrentEL`, `MPIDR_EL1` and `ID_AA64MMFR0_EL1` (**[spec]**, Arm ARM, unchecked).
- Early init must also check `ID_AA64MMFR0_EL1` (PA range, granule support) before enabling features. **[spec]**
- Vectors: `VBAR_EL1` -> 2 KiB-aligned table, 16 entries (4 sources x sync/IRQ/FIQ/SError); 128 bytes per entry. Syscalls arrive as `SVC` (sync from lower EL, 64-bit). Syscall ABI is T014's concern; the arch layer only needs a "trap frame" type and `arch_syscall_entry`. **[spec]**
- Exception syndrome: `ESR_EL1` (EC field), faulting address `FAR_EL1`. Maps onto the arch-neutral exception report (T006).

## 3. Interrupt controller: GIC
- **[verified]** QEMU `virt,gic-version=3` DTB: GICv3 distributor at 0x08000000 (64 KiB), redistributors at 0x080a0000 (0xf60000, 1 region), ITS at 0x08080000. Default `virt` (gic-version=2 / `max`) differs; pin `gic-version=3` in the invocation.
- GICv3 init order **[spec]**: enable system register interface (`ICC_SRE_EL1.SRE`), configure distributor (`GICD_CTLR` ARE+group enables), wake each core's redistributor (clear `GICR_WAKER.ProcessorSleep`, wait ChildrenAsleep=0), set `ICC_PMR_EL1`, `ICC_IGRPEN1_EL1`. Acknowledge with `ICC_IAR1_EL1`, end with `ICC_EOIR1_EL1`.
- Interrupt IDs: SGI 0-15 (IPI), PPI 16-31 (per core, timer lives here), SPI 32+ (devices). Arch-neutral layer should expose `irq_enable(n)`, `irq_ack()`, `irq_eoi(n)`, `ipi_send(core)` and treat the x86 APIC/IOAPIC the same way.
- GICv2 fallback not planned for v1.

## 4. Generic timer
- **[verified]** DTB timer node: `arm,armv8-timer`, 4 PPIs (secure phys, non-secure phys, virtual, hyp), cells `0x0d 0x0e 0x0b 0x0a` -> PPI numbers 13, 14, 11, 10 -> INTIDs 29, 30, 27, 26. The EL1 physical timer is INTID 30 (the non-secure physical timer) and virtual is 27.
- **[spec]** Registers: `CNTFRQ_EL0` (frequency, trust DTB/`CNTFRQ_EL0`, never hardcode), `CNTPCT_EL0` (counter), `CNTP_CTL_EL0` / `CNTP_TVAL_EL0` / `CNTP_CVAL_EL0` (EL1 physical timer). Use the physical timer at EL1; one-shot via CVAL maps cleanly to a tickless-capable `timer_set_deadline(ns)` arch hook. The monotonic clock is `CNTPCT_EL0` scaled by `CNTFRQ_EL0`, which gives `ax/time.h` a trivial AArch64 backend (compare x86 TSC calibration).
- `isb` is needed before reading the counter for ordering. **[spec]**

## 5. MMU and page tables
- Granule: 4 KiB, 48-bit VA, 4 levels (L0-L3), 512 entries per table. 2 MiB blocks at L2, 1 GiB at L1. Matches x86-64 page sizes, so the arch-neutral VMM can keep the same 4K/2M/1G vocabulary. **[spec]**
- Two translation roots: `TTBR1_EL1` = kernel (upper VA, shared), `TTBR0_EL1` = current user address space (swapped on context switch). This is different from x86 `CR3`, which is one root with a shared upper half. The isolation layer should say "kernel root + per-process root" instead of "load CR3".
- Memory attributes via `MAIR_EL1` indices (normal write-back, device nGnRnE, normal non-cacheable), not PAT/PCD bits. Page descriptor bits: valid, table/page, AttrIndx, AP[2:1] (RO/user), SH, AF (must be set or you fault), nG, PXN/UXN. No hardware "writable+executable" bit pair like x86 NX only: W^X is policy, set AP and PXN/UXN accordingly. **[spec]**
- ASIDs (`TCR_EL1.A1`, 16-bit when supported) avoid TLB flushes on switch; TLB ops are `tlbi` + `dsb ish` + `isb`, not `invlpg`. x86 hooks needed: `arch_tlb_flush_page`, `arch_tlb_flush_all`, `arch_tlb_flush_asid`. **[spec]**
- Cache maintenance for DMA/self-modifying code (`dc cvac`, `ic ivau`) has no x86 equivalent. Needed in ELF loader (T008) and drivers.
- Memory model is weak: the arch layer must provide `smp_mb/rmb/wmb` as `dmb ish*`, not compiler barriers. Everything lock-free written for x86 needs review.

## 6. Early console: PL011
- **[verified]** On QEMU virt: `pl011@9000000`, compatible `arm,pl011`, reg 0x09000000 size 0x1000, interrupts `<0 1 4>` = SPI 1 (INTID 33), level-high. `stdout-path` points at it.
- Polling driver **[spec]**: `UARTDR` at +0x000 (write byte), `UARTFR` at +0x018 (bit 5 TXFF: wait until clear, bit 3 BUSY). On QEMU no baud/line setup is needed; on real hardware `IBRD/FBRD/LCR_H/CR` must be programmed. v1: assume firmware already initialized it, same bounded-spin rule as `kernel/arch/x86_64/serial.c` (TX_SPIN_LIMIT).
- **O2 answered [verified]:** the PL011 page is NOT mapped at entry on base revision >= 3. The only regions Limine maps into the HHDM are Usable, Bootloader reclaimable, Executable and modules, Framebuffer (PROTOCOL.md:398-402), plus Reserved (Mapped), ACPI reclaimable and ACPI NVS at revision >= 4 (407-411). Device MMIO is in none of them. The kernel must build its own device-memory mapping (needs a `MAIR_EL1` entry other than Attr0/Attr1, allowed because the rest are "guaranteed unused", 465-469) before the first PL011 write. See section 12.
- The `ax/serial.h` interface can stay as is; AArch64 supplies `serial_init/serial_putc` backed by PL011 MMIO instead of port I/O. Note `outb/inb` in the x86 file are port I/O, so the host unit test in `tests/serial` is x86 specific; an AArch64 serial test needs an MMIO fake.

## 7. QEMU virt invocation
Cores/RAM/firmware paths all exist on Mother. Proposed command (**not yet run with a kernel**; only the machine/DTB part was run):
```
qemu-system-aarch64 -M virt,gic-version=3 -cpu cortex-a72 -smp 2 -m 512M \
  -accel tcg -display none -serial stdio -monitor none \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.fd \
  -drive if=pflash,format=raw,file=$HOME/.cache/axiovarn/<id>/AAVMF_VARS.fd \
  -drive format=raw,file=fat:rw:<esp dir>   # or an ISO/disk image, never a physical disk
```
- KVM does not apply: host is x86-64, so AArch64 guests run under TCG (slow). Tests need generous timeouts; per CLAUDE.md all tests stay in QEMU.
- Copy `AAVMF_VARS.fd` into the scratch dir first; never run against the system copy.
- `-cpu max` exercises newer features (pointer auth, BTI, LSE); start with `cortex-a72` for a boring baseline.
- Reuse the T004 harness: serial capture via `-serial file:` or `stdio` works identically; only the binary and firmware flags differ.

## 8. Suggested arch-layer interface items (for W05)
Per-arch must provide: `arch_early_console_init/putc`, `arch_cpu_id`, `arch_irq_*`, `arch_timer_*` (now/deadline), `arch_mmu_*` (kernel root, user root switch, map/unmap/flush, ASID), `arch_cache_sync_icache`, memory barriers, `arch_halt/idle` (`wfi` vs `hlt`), trap frame + syscall entry, context switch, per-CPU pointer (`TPIDR_EL1` vs `GS` base), SMP bringup (PSCI `CPU_ON` via HVC/SMC vs INIT-SIPI), and device discovery (DTB vs ACPI/PCI scan).

## 9. Open items to resolve before coding
- O1 CLOSED (section 12). Spec read, not yet observed on a running AArch64 boot.
- O2 CLOSED (section 1): not mapped at entry; the kernel must map it.
- O3 (answered in section 10: Limine provides a DTB request; DTB first.)
- O4 PSCI: **[verified]** QEMU virt DTB `/psci` has `method = "hvc"`, `cpu_on` = 0xc4000003. Real hardware may use `smc`; always read `method` from the DTB.
- Nothing under `kernel/arch/x86_64` was touched; any shared-header change needs L04's agreement.

## 10. Limine header facts (checked in `kernel/include/ax/limine.h`, vendored, commit 877c2d4)
**[verified from the header]**
- `LIMINE_DTB_REQUEST_ID` exists (`limine_dtb_response.dtb_ptr`), so O3 is answered for v1: ask Limine for the DTB. RSDP, EFI system table and SMBIOS requests also exist for later ACPI.
- Paging mode request has `LIMINE_PAGING_MODE_AARCH64_4LVL` (0, default and minimum) and `_5LVL` (1). The 4-level default matches section 5 (48-bit VA). 5-level means 52-bit VA, which needs LPA2 in hardware; do not request it in v1.
- MP request: AArch64 `limine_mp_info` has `processor_id`, `mpidr`, `goto_address`, `extra_argument`. So Limine itself brings up secondary cores and parks them until we write `goto_address`; PSCI `CPU_ON` is not needed for v1 (section 8 had it as a hook; keep PSCI only for later power-off/reset). Core identity is `mpidr`, not an APIC id.
- Memory map types include `RESERVED_MAPPED` and `EXECUTABLE_AND_MODULES`; identical to x86, so a shared memmap consumer works.
**O1 closed** by section 12 (PROTOCOL.md pinned at 877c2d4, sha256 3e702cd9dbfa2ead76eab5b34479fbc507b031d599b56fb5eb1db743cfd08f68, 2241 lines, checked by me against `git show agent/L06:third_party/limine-protocol/PROTOCOL.md`). This is the spec, not a test: nothing has run on AArch64.

## 11. AArch64 equivalent for each of W06's 13 leak findings (docs/arch-leak-survey.md, 9d11f63)
| # | x86-64 today | AArch64 equivalent |
|---|---|---|
| 1 | `cli` in `panic.c` | `arch_irq_disable()` = `msr daifset, #0xf` masks Debug, SError, IRQ, FIQ (`#2` for IRQ only). Panic should mask all four. Save/restore variant reads `DAIF` (`mrs x0, daif`). |
| 2 | `hlt` panic loop | `arch_halt()` = mask DAIF, then loop on `wfi`. Same noreturn contract. |
| 3 | `hlt` idle loop | `arch_cpu_idle()` = `wfi` (interrupts must be unmasked in DAIF or wake-up needs `wfe`/pending-IRQ semantics; `wfi` wakes on a pending masked IRQ but does not take it, so the scheduler idle loop must unmask first, same discipline as `sti; hlt`). Use `dsb sy; wfi` only if needed. |
| 4 | COM1 0x3F8 in `ax/serial.h` | `early_console_*` backed by PL011 MMIO at the DTB `stdout-path` address (0x09000000 on QEMU virt): poll `UARTFR.TXFF` (+0x18), write `UARTDR` (+0x00). The shared 16550 driver idea in W06's hook works only for x86-64/i686; AArch64 platforms can also have 16550-style MMIO UARTs (many SBCs), so keep the register-accessor abstraction MMIO-capable and add a PL011 driver beside it. Address comes from DTB, not a constant. |
| 5 | `bootcheck.c` reads Limine structs | `boot_get_framebuffer()` and friends are arch neutral. AArch64 additions the bootinfo layer must carry: `boot_get_dtb()` (Limine DTB request), `boot_cpu_list()` with `mpidr` instead of LAPIC id. No `__x86_64__` branches in core. |
| 6 | Vendored `limine.h` location | No AArch64 change. The header already has `__aarch64__` branches (MP info, paging mode), so one vendored copy serves both arches. |
| 7 | `boot.c` `_start`/stack/halt are x86, Limine requests are shared | AArch64 `kernel/arch/aarch64/start.S` needs: set `SP`, zero `.bss` if not done, install `VBAR_EL1`, enable FP/SIMD access (`CPACR_EL1.FPEN`) if kernel flags allow it, then call `kmain`. Requests move to the shared `kernel/boot/limine.c`, so the AArch64 `_start` must be tiny and the request list must stay identical. The x86 `boot.c` split still needs L04/L06 agreement; AArch64 files are new and conflict with nobody. |
| 8 | `usize/uintptr` fixed to `u64` | Fine on AArch64 LP64 (`__UINTPTR_TYPE__` is 64-bit), so the compiler-type fix is harmless. Note AArch32 (ILP32) is not in scope; i686 is the 32-bit target. `%p` width 16 hex digits stays correct. |
| 9 | `KLINKER` fixed to x86 path | `ARCH=aarch64` selects `kernel/arch/aarch64/linker.ld`. Higher-half base in the upper VA range (e.g. 0xffffffff80000000 under TTBR1), 4 KiB aligned sections; keep `.text` 4K-aligned so W^X mapping per section works. |
| 10 | `KTARGET=x86_64-unknown-none-elf` | `aarch64-unknown-none-elf` (clang `--target=aarch64-unknown-none-elf`), or `aarch64-none-elf` for a GCC cross toolchain. Check clang/lld on Mother supports it before the first build (not run yet). |
| 11 | `-mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel` | AArch64 has no red zone and no SSE. Equivalent safety flags: `-mgeneral-regs-only` (stops the compiler using FP/SIMD in kernel code, the analogue of `-mno-sse`), `-mno-outline-atomics` (avoid libgcc/compiler-rt helper calls), `-mcmodel=small` or `tiny`/`large` as the link layout needs (there is no `kernel` model; `small` covers a +/-4 GiB range, which needs care in the upper half: verify with a real link, open item O5), `-mstrict-align` if code may run with MMU off or on device memory. Keep `-ffreestanding -fno-pic` generic. |
| 12 | `KSRC` finds every `*.c` | AArch64 has `.S` files (`start.S`, `vectors.S`, `context.S`). CORRECTION (W05): `kernel/Makefile.inc` on main already collects `*.S` as `KASM`, so only the per-arch filtering is missing; my earlier `.S` remark was written against a stale checkout. |
| 13 | No `ax/arch.h` | `kernel/arch/aarch64/include/` holds inline wrappers (`msr`/`mrs` based). Reserve extra names from W06's list with AArch64 meaning: `arch_read_timestamp` = `isb; mrs x0, cntpct_el0` (plus `cntfrq_el0` scaling, section 4), `arch_cpu_id` = `mpidr_el1` affinity fields (Aff0 [7:0], Aff1 [15:8], Aff2 [23:16], Aff3 [39:32]; mask them, not the whole register, since MPIDR also has the MT and U bits), `arch_set_page_table_root` splits into kernel-root (TTBR1) and user-root (TTBR0 + ASID), `arch_tlb_flush_*` = `tlbi` + barriers, `arch_syscall_entry` = `SVC` vector. |

Reserved extra hooks I recommend adding to W06's list: `arch_dcache_clean/invalidate_range`, `arch_icache_sync`, `arch_mb/rmb/wmb`, `arch_irq_ack/eoi`, `arch_timer_set_deadline`, `arch_mmio_read/write` (volatile plus the right barrier; x86 can be plain loads/stores).

Open item O5: **[partly verified]** clang accepts `--target=aarch64-unknown-none-elf -ffreestanding -fno-pic -mgeneral-regs-only -mno-outline-atomics -mcmodel=small` and produces an AArch64 ELF object, and `ld.lld` is installed. A real upper-half link of a stub is still not run.

## 12. Limine AArch64 entry state, read from PROTOCOL.md (O1)
Source: `third_party/limine-protocol/PROTOCOL.md` as vendored on `agent/L06` (a3a134f), sha256 verified by me = 3e702cd9...f68 (matches L06's value), 2241 lines. Everything below is **[verified from the spec text]** with line numbers; none of it is **[observed]** because no AArch64 kernel has run.

| Item | Spec text | Lines |
|---|---|---|
| PC | ELF entry, or the Entry Point request | 580-582 |
| Exception level | rev < 6: always EL1. rev >= 6: EL2 with VHE if bootloader is at EL2 and VHE exists, else EL1, never EL2 without VHE | 589-594 |
| EL2 entry state | `HCR_EL2` E2H=1, TGE=1, RW=1, SWIO=1, others 0; `CPTR_EL2`=0; `CNTHCTL_EL2` bits 0,1 = 1; `HSTR_EL2`=0; `*_EL12` undefined | 638-651 |
| `VBAR_EL1` | undefined, kernel must load its own | 584-585 |
| Interrupts | `PSTATE.{D,A,I,F}` all masked; other PSTATE fields 0 at rev >= 6, undefined before | 596-598 |
| `SCTLR_EL1` | M, I, C = 1; A = 0; SA, SA0 = 1; rev >= 6: other bits 0 except bits 29,28,23,22,20,11,8,7 = 1; before rev 6: reset/reserved values | 600-605 |
| `CPACR_EL1` | rev >= 6: 0 (FP/SIMD/SVE trap) and the kernel must enable before use; before 6 not specified | 607-609 |
| Granule | 4 KiB for both TTBRs | 611 |
| `TCR_EL1` | T0SZ = T1SZ = 16 (4-level, 48-bit VA) or 12 (5-level, 52-bit, with DS=1). rev >= 6 also: IPS from `ID_AA64MMFR0_EL1.PARange`, TG0/TG1 4 KiB, SH0/SH1 Inner Shareable, IRGN/ORGN Write-Back RW-Allocate, all other fields 0. Before rev 6: SH0/SH1 are **Outer** Shareable, rest unspecified | 613-622 |
| `TTBR1_EL1` | bootloader higher-half tables (in bootloader-reclaimable memory, layout undefined) | 624, 413-415 |
| `TTBR0_EL1` | identity map only at base revision 0; unspecified for all other revisions and free for the kernel to use | 625-627 |
| `MAIR_EL1` | rev >= 4: Attr0 = 0xff (Normal WB RW-Allocate), Attr1 = framebuffer caching type, other entries unused. Before rev 4: contains those two modes in unspecified order | 285-290, 465-469, 462-463 |
| Mappings | Executable and HHDM use Attr0; framebuffer uses its own attribute; HHDM base may vary per boot and must be discovered via the HHDM request | 453-460, 420-423 |
| Boot services | exited if booted by EFI | 629 |
| Stack | `SP` at top of a >= 64 KiB stack in bootloader-reclaimable memory (or Stack Size request size); `X30` = 0, so never return from entry; all other GPRs 0 | 631-636 |
| Secondary CPUs | `goto_address` write starts the parked CPU with `X0` = pointer to its `limine_mp_info`; same state as the BSP; stack follows Stack Size request. `mpidr` is the affinity fields with Res1/U/MT masked off. `processor_id` is the ACPI UID (0 on non-ACPI) | 1236-1285 |
| DTB | `dtb_ptr` is a virtual (HHDM) pointer into bootloader-reclaimable memory; no response if no DTB; ignore `/chosen` | 1926-1933 |
| Paging mode | request values 4LVL (0, default, min) and 5LVL (1) | 1100-1109 |

### Consequences for the design
1. **Base revision.** CORRECTED: `kernel/arch/x86_64/boot.c` on main (7467771) now requests `LIMINE_BASE_REVISION(4)` (line 17 there; L06 said 18), not 3 as I wrote earlier from a stale checkout. Revision 4 already gives the MAIR guarantee (Attr0 = 0xff, Attr1 = framebuffer type, others unused: PROTOCOL.md:285-290, 465-469) and the ACPI/reserved-mapped HHDM regions (407-411), so my "no MAIR guarantee" point only applied to revision 3 and is withdrawn for revision 4 and up. The defined PSTATE/SCTLR/CPACR/TCR state still starts at 6. Recommendation: the AArch64 build requests the highest revision the pinned header supports and the kernel *re-establishes* every register it relies on instead of trusting the entry state (sets `VBAR_EL1`, `MAIR_EL1`, `TCR_EL1`, `CPACR_EL1`). The base revision value must therefore be per-arch, not a shared constant (new hook for W05). **[verified]** `LIMINE_BASE_REVISION(N)` takes N as a macro argument (`kernel/include/ax/limine.h:38`), so any N compiles; the bootloader decides at run time and `LIMINE_BASE_REVISION_SUPPORTED` (limine.h:40, `(VAR)[2] == 0`) reports it. L06 reports Limine 12.9.4 confirmed revision 4 on x86-64 UEFI and BIOS and L06-W02 booted 5 and 6 on x86-64; none of that was AArch64 and I did not re-run it.
2. **EL2/VHE decision (open design question, L14/W05).** With revision >= 6 on real hardware the kernel may start at EL2 with VHE. Then `*_EL1` accessors transparently hit EL2 registers (640-642), the PSCI conduit must be `smc` rather than `hvc` (a guest cannot HVC to itself; my inference, not in the spec), and any code that wants a true EL1 would need `*_EL12` which is undefined at entry (651). Safe v1 choices: request a base revision below 6 (always EL1) or explicitly support both ELs. QEMU virt with default options has no EL2 (not run by me), so tests would only exercise EL1.
3. **Early console needs its own mapping.** Since PL011 is not mapped (see section 1), the very first serial output of an AArch64 kernel needs a tiny bootstrap: choose a `MAIR_EL1` index for device-nGnRnE (Attr2 or higher, allowed by 289-290), and map the UART page. Since `TTBR0_EL1` is unspecified and free at revision >= 1 (626-627), the least invasive way is identity-mapping the UART page in a kernel-owned TTBR0 table, or adding it to a kernel-owned copy of the TTBR1 tables at an HHDM-like address. This differs from x86, where COM1 is port I/O and always reachable, so `early_console_init()` cannot assume MMIO works on AArch64 before the MMU setup step. Not run.
4. **TCR/shareability.** Before revision 6, Limine's tables are Outer Shareable (621-622). Do not extend Limine's tables for SMP use; build our own with Inner Shareable and our own `TCR_EL1`, and switch `TTBR1_EL1` once the PMM exists (T005). Until then, keep to Limine's mappings.
5. **FP/SIMD.** Rev >= 6 disables FP at entry (607-609), earlier revisions are unspecified. Either way the kernel is built with `-mgeneral-regs-only` (section 11 #11) and should still write `CPACR_EL1` explicitly.
6. **SMP.** Secondary CPUs arrive with `X0` = their info pointer and the same register state as the BSP, so they need no PSCI. `mpidr` is already masked, so `arch_cpu_id` maps from that value, not from `mrs mpidr_el1`.

## 13. EL1-only versus EL2/VHE: options and recommendation (for L04 and L06 to decide)
Facts, all from PROTOCOL.md (pinned 877c2d4), no test run: revision < 6 always enters at EL1 (594); revision >= 6 enters at EL2 with VHE when the bootloader is at EL2 and VHE exists, else EL1, never EL2 without VHE (589-593). Earlier text in this file saying "v1: panic at EL2" was my rule, and it only makes sense together with option A below.

| | A: request base revision 5 (EL1 always) | B: request revision 6, support EL2+VHE |
|---|---|---|
| Entry EL | EL1 | EL1 or EL2 (VHE), decided by hardware; the kernel must handle both |
| `CPACR_EL1` | not specified: kernel writes it | 0 at entry: kernel writes it (same work) |
| `TCR_EL1` | `T0SZ/T1SZ` and `DS` only, SH is Outer Shareable, rest unspecified: kernel replaces `TCR_EL1` once it owns its tables | IPS, TG, SH Inner, IRGN/ORGN pinned, rest 0 (615-620): usable as is, but still replace when we own tables |
| `SCTLR_EL1`, PSTATE | partly undefined: kernel sets what it needs | fully defined (597-605) |
| `MAIR_EL1` Attr0 = 0xff, Attr1 = framebuffer | guaranteed from revision 4, so yes at 5 | yes |
| `TTBR0_EL1` | unspecified, free from revision 1 | same |
| PL011 | not mapped (rev >= 3), kernel maps it | same |
| Extra work | none | accessors must work under VHE redirection (640-642); real EL1 registers `*_EL12` are undefined at entry (651); PSCI conduit must be `smc` when at EL2 (my inference, not spec text); an EL2 kernel cannot later host KVM-style virtualization without a design for it |
| Test coverage | QEMU virt default has no EL2 (not run by me), so only EL1 is exercised | EL2+VHE would need `-M virt,virtualization=on` and a CPU with VHE (`-cpu max`), not run by me; two paths to test |
| Upside | one code path, simplest v1; revision 5 still carries every guarantee the design relies on | defined register state, and future-proof for a hypervisor role |
| Downside | Limine does the EL2->EL1 drop itself; we can never be entered at EL2 | more code and tests for no v1 feature |

**Status: option A is accepted as the plan of record for design by L06; the actual revision is decided with L04 when AArch64 bring-up is scheduled.** Recommendation text, for the record: option A. The AArch64 build requests base revision 5 (the highest below 6; any N compiles, so acceptance is a run-time Limine decision, see section 12), keeps the EL1-only rule with a `CurrentEL` check that halts with a serial message if the kernel is ever entered at another EL, and re-initialises `VBAR_EL1`, `CPACR_EL1`, `TCR_EL1` and the extra `MAIR_EL1` entries itself. Revisit when a hypervisor feature is planned; then switch to revision 6 and take on option B's costs deliberately. Consequence for shared code: L06 decided in principle that the base revision is a per-arch constant in the arch directory and AArch64 gets its own `boot.c` (x86-64 uses 4 today, AArch64 would use 5), so the x86 file does not need to change.
