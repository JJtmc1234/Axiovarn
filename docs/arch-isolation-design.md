<!-- SPDX-License-Identifier: MIT -->
# Architecture isolation layer: design (T013, step 1)

Status: PROPOSAL, design only. Author: L14-W05 (team W05 to W09). L04 answered the open
questions on 2026-11-28 (section 14); sections 1 to 13 are the working text, section 14 overrides them
where they differ.
Nothing in this document changes code. `kernel/arch/` belongs to L04, so every
move below needs L04's agreement before anyone touches it.

Basis: the tree at `main` 1a86add plus later merges (read on 2026-11-28):
`kernel/arch/x86_64/*`, `kernel/include/ax/*.h`, `kernel/sched/*`, `kernel/core/*`,
`docs/TARGET.md` (x86-64 primary, AArch64 secondary, i686 eventually),
`docs/ARCHITECTURE.md`. Statements about "today" are from reading those files;
I built and ran nothing.

## 1. Goals and non-goals

Goals
1. Portable kernel code (`kernel/core`, `sched`, `mm`, `fs`, `lib`) never names a
   register, instruction, port, MSR or segment, and includes no x86 header.
2. One directory per architecture, with a fixed, small, documented contract.
3. A second architecture can be brought up by implementing the contract, with
   no edits to portable code.
4. The x86-64 port keeps working at every step; migration is incremental.

Non-goals (this step): device drivers (APIC, GIC, PCI), SMP bring-up details,
the userspace ABI per arch, the Linux syscall table per arch (T014), module
loading, and the choice of the i686 boot path (see open questions).

## 2. What leaks today (evidence)

Portable code that is currently x86-specific:

| Where | Leak |
|---|---|
| `include/ax/irq.h`, `exception.h` | include `ax/cpu.h`; handlers take `struct ax_regs *` which is the x86-64 ISR frame (rax..r15, rip, cs, rflags, rsp, ss) |
| `include/ax/cpu.h` | x86 `inb/outb/rdmsr/wrmsr/cr2/cr3/rdtsc` plus the frame; named as if generic |
| `include/ax/sched.h` | `struct ax_thread` has `rsp` (must be first, used by asm), `fs_base`, RSP0 `kstack_top`; `ax_sched_irq_save` uses `pushfq/cli`, tests `0x200`; `ax_sched_halt` is `sti; hlt; cli` |
| `sched/switch.c` | x86-64 `ax_ctx_switch` and `ax_ctx_prepare` inside `kernel/sched/`, not `kernel/arch/` |
| `core/main.c`, `core/panic.c` | inline `hlt`, `cli` |
| `core/debug_exit.c` | `outl` to an I/O port (QEMU isa-debug-exit); only valid on x86 |
| `core/printk.c` -> `serial.h` | COM1 16550 by port I/O; the header comment says COM1 0x3F8 |
| `include/ax/boot.h` | `ax_boot_info` is Limine shaped: `hhdm_offset`, `rsdp_phys` (ACPI). AArch64 would use ACPI or a device tree |
| `include/ax/gdt.h`, `ioapic.h` | x86-only, correctly under `ax/` but not marked arch-private (`ax/time.h` no longer exists on main; `time_now.h:3` has a stale comment about it) |
| `Makefile.inc` | `KTARGET`, `KLINKER` and the `-mno-sse -mcmodel=kernel` flags are hardwired to x86-64 |
| `include/ax/arch.h` | only `arch_init()`; its comment documents the x86 init order (gdt, idt, lapic, ioapic, pic) |

Already good and worth keeping as the pattern: `ax/time_now.h` (arch-neutral
clock), `struct ax_sched_arch_ops` (hook table instead of `#ifdef`),
`AX_HOST_TEST` stubs, and the `ax_` prefix everywhere.

## 3. Directory layout

```
kernel/
  include/ax/              portable headers only (no arch includes)
  include/ax/arch/         the arch CONTRACT headers (this document, section 4)
  arch/
    x86_64/                exists today; owner L04
      include/ax/asm/      x86-64 private/inline pieces (types, frame, barriers)
      boot.c  cpu.c  trap.c  mmu.c  timer.c  console.c  switch.S  isr.S  linker.ld
    aarch64/               later
    i686/                  later
    host/                  stub arch for host unit tests (optional, section 8)
  core/ sched/ mm/ fs/ lib/   portable
```

Build selection: top-level `ARCH ?= x86_64` (from Kconfig `CONFIG_ARCH_*`).
`Makefile.inc` derives `KTARGET`, `KLINKER`, per-arch `KCFLAGS_ARCH` and the
include path `-Ikernel/arch/$(ARCH)/include` from it, and compiles
`kernel/arch/$(ARCH)/**` instead of `find kernel -name '*.c'` picking every
arch. `find` today would also compile `kernel/arch/aarch64`, so the source
list must be filtered by `$(ARCH)` before a second arch is added.

Rule: `kernel/include/ax/arch/*.h` declare the contract and may include
`<ax/asm/*.h>` (resolved to the selected arch). Portable `.c` files may include
`ax/arch/*.h` but never `kernel/arch/<x>/...` directly and never `ax/asm/*.h`
directly. A CI grep check (cheap, host-side) enforces this; see section 8.

## 4. The contract

Naming: `ax_arch_*` for functions. Types are fixed width. `ax_` prefix, `<ax/arch/NAME.h>`.
Everything below is a proposal; signatures marked (existing) already exist.

### 4.1 Boot info (`ax/arch/boot.h`)

Make `struct ax_boot_info` arch neutral and filled by the arch's boot shim
(today `arch/x86_64/boot.c`, Limine):

```c
struct ax_boot_info {
	uint64_t hhdm_offset;     /* virt = phys + offset for RAM; 0 if no direct map */
	uint64_t acpi_rsdp_phys;  /* 0 if none (today: rsdp_phys) */
	uint64_t dtb_phys;        /* 0 if none (AArch64 device tree) */
	uint64_t fb_phys;         /* later: framebuffer description */
	/* memory map via the existing ax_boot_memmap_*() accessors */
};
const struct ax_boot_info *ax_boot_info(void);   /* existing */
```

The memory map accessors and `enum ax_memmap_type` are already neutral and stay.
`kmain()` stays portable and is entered by arch code with: C runtime ready (stack,
zeroed `.bss`, FPU/SIMD state per kernel policy), interrupts off, boot info valid.
Contract on `kmain` entry is part of the interface and is written down per arch.

### 4.2 CPU init and primitives (`ax/arch/cpu.h`)

```c
void     arch_early_init(void);        /* before printk: console out, traps. replaces serial_init's role in kmain */
void     arch_init(void);              /* existing; later phase: timers, irq controller, enable interrupts */
void     ax_arch_wait_for_irq(void);   /* idle: x86 `sti; hlt; cli` as one sequence, no lost wakeup (W06's name; replaces ax_arch_halt) */
void     ax_arch_halt_forever(void) __attribute__((noreturn)); /* x86 `cli; hlt` in a loop: panic, kmain tail (W06's name; replaces ax_arch_idle_forever) */
unsigned long ax_arch_irq_save(void);  /* returns opaque flags; replaces ax_sched_irq_save */
void     ax_arch_irq_restore(unsigned long flags);
void     ax_arch_irq_enable(void);  void ax_arch_irq_disable(void);
unsigned ax_arch_cpu_id(void);         /* 0 until SMP exists */
void     ax_arch_relax(void);          /* spin hint: pause / yield */
uint64_t ax_arch_cycles(void);         /* monotonic cycle counter: rdtsc / CNTVCT */
```

`ax_arch_irq_save` returns `unsigned long` flags so the caller never
interprets bits (today `sched.h` tests `0x200`).

Port I/O and MSRs are not portable: `inb/outb/rdmsr/wrmsr/cr2/cr3` move to
x86-private `ax/asm/x86.h`, and only code under `kernel/arch/x86_64` (and x86-only
drivers marked as such in Kconfig) may use them.

### 4.3 Interrupts and exceptions (`ax/arch/trap.h`)

Replace the x86 frame in portable signatures with an opaque type:

```c
struct ax_trapframe;                                   /* defined per arch in ax/asm/trapframe.h */
typedef struct ax_trapframe ax_regs_t;                 /* transition alias: struct ax_regs */

/* accessors for portable code (panic, debugger, syscall, signals) */
uintptr_t ax_tf_ip(const struct ax_trapframe *);       void ax_tf_set_ip(struct ax_trapframe *, uintptr_t);
uintptr_t ax_tf_sp(const struct ax_trapframe *);
int       ax_tf_from_user(const struct ax_trapframe *);
unsigned long ax_tf_syscall_nr(const struct ax_trapframe *);   /* with args/ret accessors; T014 */
unsigned  ax_tf_vector(const struct ax_trapframe *);  /* arch vector/cause, opaque but loggable */

/* portable handler registration (existing semantics preserved) */
typedef void (*ax_irq_fn)(struct ax_trapframe *, void *arg);                  /* existing shape */
typedef struct ax_trapframe *(*ax_irq_frame_fn)(struct ax_trapframe *, void *);/* existing: may return another frame */
int  ax_irq_register(unsigned irq, ax_irq_fn, void *arg);          /* existing, but see below */
void ax_irq_eoi(unsigned irq);
int  ax_exception_set_hook(unsigned kind, ax_exception_hook_fn);    /* existing */
void ax_dump_regs(const struct ax_trapframe *);                     /* existing */
```

Decisions needed from L04 here (see open questions): x86 "vector" numbers (32..255)
are an x86 concept; AArch64 GIC uses INTIDs and has no 256 vector table. I
propose the portable API speaks in logical IRQ numbers (`ax_irq_*(irq, ...)`),
and the x86-64 backend maps irq -> vector internally via its existing
`ax_irq_alloc_vector`. `ax_irq_request_isa` stays x86-only (ISA/IOAPIC), under
`ax/asm/` or a Kconfig'd driver.

Exception classes the portable layer needs, as an enum mapped per arch from
vectors/ESR: page fault (with fault address and access type), undefined
instruction, breakpoint, alignment, arithmetic, NMI-like, other. This replaces
raw vector numbers 0..31 in portable hooks.

### 4.4 MMU (`ax/arch/mmu.h`)

Portable mm owns policy (address spaces, VMAs, the allocator); the arch owns the
page-table format. Contract:

```c
#define AX_PAGE_SIZE   /* arch constant, 4096 on all three targets */
typedef struct ax_aspace ax_aspace_t;    /* arch page-table root + ASID; opaque */

enum { AX_MAP_R=1, AX_MAP_W=2, AX_MAP_X=4, AX_MAP_USER=8, AX_MAP_DEVICE=16, AX_MAP_NOCACHE=32, AX_MAP_GLOBAL=64 };

int   ax_arch_map(ax_aspace_t *as, uintptr_t va, uint64_t pa, size_t len, unsigned flags);
int   ax_arch_unmap(ax_aspace_t *as, uintptr_t va, size_t len);
int   ax_arch_protect(ax_aspace_t *as, uintptr_t va, size_t len, unsigned flags);
int   ax_arch_translate(ax_aspace_t *as, uintptr_t va, uint64_t *pa, unsigned *flags);
void  ax_arch_aspace_switch(ax_aspace_t *as);
ax_aspace_t *ax_arch_aspace_create(void);  void ax_arch_aspace_destroy(ax_aspace_t *);
void  ax_arch_tlb_flush_page(uintptr_t va);  void ax_arch_tlb_flush_all(void);
void *ax_phys_to_virt(uint64_t pa);  uint64_t ax_virt_to_phys(const void *);   /* direct map, arch-defined base */
```

Constants the arch defines: kernel/user split, `AX_KERNEL_BASE`, direct map
base, max physical bits. W-gap: `kernel/mm` (T005, L04) does not exist on `main`
yet (`ax/alloc.h` is only a hook stub, `ax_mmio_map` is a weak stub in
`arch_init.c`), so this section should be reconciled with L04's T005 design
before anyone codes it. `ax_mmio_map(phys,len)` is already neutral and belongs
here as `AX_MAP_DEVICE`.

### 4.5 Context switch and thread state (`ax/arch/context.h`)

```c
struct ax_arch_ctx;                                    /* per-thread saved kernel context, arch-defined */
void ax_arch_ctx_init(struct ax_arch_ctx *, void *stack_base, size_t stack_size,
                      void (*entry)(void *), void *arg);        /* replaces ax_ctx_prepare */
void ax_arch_ctx_switch(struct ax_arch_ctx *old, struct ax_arch_ctx *next);  /* replaces ax_ctx_switch */
void ax_arch_user_ctx_set_tls(struct ax_arch_ctx *, uintptr_t tls);          /* replaces fs_base */
void ax_arch_set_kernel_stack(uintptr_t top);          /* RSP0 / SP_EL1 on user entry */
void ax_arch_enter_user(uintptr_t ip, uintptr_t sp, uintptr_t arg) __attribute__((noreturn));
```

`struct ax_thread` then embeds `struct ax_arch_ctx ctx;` instead of `uint64_t rsp`
and `fs_base`/`kstack_top`. Today `rsp` must be the first field because asm
assumes offset 0; with the type behind accessors, no asm needs to know the thread
layout (switch takes `ctx` pointers). The existing `struct ax_sched_arch_ops`
hook table collapses into these calls: `get/set_fs_base` -> TLS accessors,
`set_rsp0` -> `ax_arch_set_kernel_stack`. Callee-saved-only voluntary switch,
as in today's `ax_ctx_switch`, stays the contract (documented per arch).
FPU/SIMD policy: kernel is built `-mno-sse`; user FP state save/restore is
`ax_arch_fpu_save/restore(struct ax_arch_ctx *)`, deferred until user threads
use FP (not needed for step 2).

### 4.6 Atomics and barriers (`ax/arch/atomic.h`)

Use compiler builtins, not per-arch asm, wherever possible. Contract:
`ax_atomic_t`/`ax_atomic64_t` with load/store/add/cas/xchg wrapping C11
`__atomic_*` (clang supports all three targets; i686 lacks native 64-bit
atomics without `cmpxchg8b`, which is fine on every i686 CPU we care about, but
the baseline CPU level for i686 must be stated in TARGET.md). Barriers:
`ax_barrier()` (compiler), `ax_mb()`, `ax_rmb()`, `ax_wmb()` (SMP), `ax_dma_rmb/wmb()`
and `ax_io_mb()` for device ordering. x86 maps most to compiler barriers or
`mfence`; AArch64 to `dmb ish/ishld/ishst`, `dsb`, `isb`. Spinlock primitives
(`ax_spinlock_t`) are portable code on top of these plus `ax_arch_relax`.
The memory model gap matters: x86 is strong, AArch64 is weak, so portable code
written against x86 behaviour only will have latent bugs. The lock/atomic API
must be the only way portable code does cross-CPU synchronisation.

### 4.7 Timers and clock (`ax/arch/timer.h`)

```c
uint64_t ax_arch_clock_ns(void);                         /* monotonic, ns; replaces direct TSC use */
int      ax_arch_timer_init(void);                       /* calibrate */
void     ax_arch_timer_oneshot(uint64_t delta_ns);       /* or periodic: ax_arch_timer_periodic(hz) */
void     ax_arch_timer_set_handler(ax_irq_fn);           /* the tick that drives the scheduler */
uint64_t ax_time_now(void);                              /* existing, wall clock, ax/time_now.h */
```

x86: TSC (calibrated against PIT/HPET today) + LAPIC timer. AArch64: generic
timer (`CNTFRQ`, `CNTV`). i686: LAPIC where present, else PIT. The portable
scheduler only needs "periodic tick at HZ" and "monotonic ns".

### 4.8 Early console and debug exit (`ax/arch/console.h`)

```c
void ax_arch_early_putc(char c);     /* polled, usable before any allocator or irq; replaces serial_putc */
void ax_arch_debug_exit(int code);   /* test harness exit: QEMU isa-debug-exit on x86, PSCI SYSTEM_OFF plus serial markers on AArch64 (semihosting withdrawn, section 14) */
```

`serial.h` keeps `serial_init/putc/puts` as a thin portable wrapper
(`ax_console`) over `ax_arch_early_putc`; `printk` stays unchanged. `ax_debug_exit`
(`core/debug_exit.c`) becomes a one-line call to `ax_arch_debug_exit`. The test
harness (T004, L08) depends on the exact exit code mapping, so it must be listed
per arch in the test docs, and the debug-exit device mapping must not change for
x86-64.

### 4.9 Misc contract items

* `ax_arch_panic_prepare()` (disable interrupts, stop other CPUs later).
* `ax_arch_backtrace(const struct ax_trapframe *, ...)` (frame-pointer walk; arch knows the frame convention).
* `AX_ARCH_NAME` string and `AX_ARCH_*` feature macros (`HAS_PORT_IO`, `HAS_IOAPIC`) that
  Kconfig can use for gating x86-only drivers.
* Syscall entry (`SYSCALL` / `SVC`) belongs to the arch; the portable table dispatch
  gets decoded args via `ax_tf_syscall_*` (4.3). Coordinate with T014.

## 5. Mapping onto the existing `kernel/arch/x86_64`

No file needs to be rewritten for the first steps. Mostly it is relocation of
declarations and renames behind the new headers.

| Contract area | Exists today | Change |
|---|---|---|
| Boot info | `arch/x86_64/boot.c`, `ax/boot.h` | add `dtb_phys`, rename `rsdp_phys` later; memmap API unchanged |
| CPU init | `arch_init()` in `arch_init.c` (gated by `AX_ARCH_ENABLE_INTERRUPTS`), `gdt.c`, `idt.c`, `exception.c` | keep; add `arch_early_init`; document init order in the x86 dir, not in `ax/arch.h` |
| Primitives | `ax/cpu.h` inline asm | split: neutral (`ax_arch_irq_*`, `halt`) -> new header; x86-only (`inb/outb/msr/cr*`) -> `ax/asm/x86.h` |
| Interrupts | `isr.S`, `idt.c`, `exception.c` on main; `irq.c`, `lapic.c`, `ioapic.c`, `pic.c` are referenced by `arch_init.c`/headers but NOT on main at 7467771 (sibling branches) | keep as the x86 backend; `ax_regs` becomes `struct ax_trapframe` behind accessors (rename, layout unchanged, `isr.S` untouched) |
| MMU | T005 in progress (L04); only stubs on main | design with L04 before they merge |
| Context switch | `kernel/sched/switch.c` | move file to `kernel/arch/x86_64/switch.c` unchanged; signature wrapper `ax_arch_ctx_*` |
| Thread state | `struct ax_thread` x86 fields; `sched_arch.c` already in arch dir | `struct ax_arch_ctx` embedded; `sched_arch.c` shrinks to nothing |
| Atomics/barriers | none (single CPU today) | new header; x86 backend trivial |
| Timers | `ax_clock_init`, `ax_timer_init`, `lapic_timer`, `refclk` are called from `arch_init.c` but their files are not on main at 7467771 | wrap behind `ax_arch_clock_ns` / periodic tick once they land |
| Early console | `arch/x86_64/serial.c`, `ax/serial.h`, `core/debug_exit.c` | `serial.c` becomes `console.c` implementing `ax_arch_early_putc`; debug exit moves into arch |
| Link/build | `arch/x86_64/linker.ld`, `Makefile.inc` hardcodes | `ARCH` variable, arch fragments `kernel/arch/$(ARCH)/Makefile.inc` |

## 6. Migration plan (each step keeps x86-64 booting)

0. This document reviewed by L04 and Archie; decisions on the open questions.
1. Add `ax/arch/*.h` declaring the contract; no implementations. (Additive.)
2. Portable users switch to the new names via thin x86 inline/`.c` shims
   (`ax_sched_irq_save` -> `ax_arch_irq_save`, `core/panic.c` and `main.c` halts, `debug_exit`).
   x86 behaviour identical. Requires L04's agreement because the shims live in `kernel/arch/x86_64`.
3. `struct ax_regs` -> `struct ax_trapframe` plus accessors; portable code
   stops reading `regs->rip` etc.
4. Move `sched/switch.c` under arch; `struct ax_arch_ctx` in `ax_thread`.
5. `ARCH` variable in the build; host-side layering check (section 8) in CI.
6. Prove the layering with a second arch that only needs to link: either a
   freestanding `arch/host` stub for unit tests or an AArch64 `virt` boot to
   serial (QEMU `-M virt -cpu cortex-a57 -display none`) that prints one line.
   i686 afterwards.

Steps 2 to 4 touch L04-owned directories; steps 1 and 5 can be done by others
(L14) without touching `kernel/arch/x86_64`, except the per-arch fragment.

## 7. Risks

* L04 is mid-change (T005, T006): header or struct renames will conflict. Do steps in
  L04's gaps, or let L04 apply them; this document should be a tracked issue for them, not a drive-by patch.
* `ax_regs` layout is an ABI with `isr.S` (header comment says so). Renaming the
  type is safe; reordering is not.
* `AX_HOST_TEST` builds (`tests/host/sched`) compile `sched.c` on the host. Any
  new arch header must keep that working, which is a reason for the `arch/host` stub.
* Weak symbol stubs in `arch_init.c` (`ax_mmio_map`, `ax_irq_dispatch`) hide missing
  pieces; per arch we should prefer link errors for unimplemented contract functions.
* i686: Limine's support for a 32-bit kernel entry is unverified by me; the boot
  protocol decides `ax_boot_info` content. Check Limine's documented protocol before promising i686.
* The weak-memory-model point in 4.6: nothing on x86 will catch AArch64 ordering bugs.
  Only a real AArch64 run in QEMU (TCG, not KVM, on this x86 host) can.

## 8. Verification (to do in later steps, none run yet)

* Layering check: `rg -n 'include <ax/(cpu|gdt|ioapic|asm/)' kernel/{core,sched,mm,fs,lib}` must be empty;
  also `rg '__asm__|asm volatile'` outside `kernel/arch`. Scriptable on the host, no QEMU.
* x86-64 regression: existing boot test (T004 harness) passes unchanged after each step.
* AArch64 smoke (step 6): `qemu-system-aarch64 -M virt -display none -serial stdio` prints the banner line.
  QEMU only, `-display none`, no disk writes.
* Host unit tests of portable code against `arch/host`.

## 9. Open questions for L04 (via L14)

Status: questions 1 to 8 (8 is the prefix question in section 10) are ANSWERED, see section 14. Questions 12 and 15 were answered later (section 15), 13 (section 16, 16.3a), 9 and 11 by L06 (section 17). Still open: 10 (Archie/Atlas), 14 (JJ).

1. Opaque `ax_trapframe` + accessors, or keep `struct ax_regs` and define it per arch with the same name?
2. Logical IRQ numbers vs x86 vectors in the portable API (4.3).
3. Does T005's MMU design (`kernel/mm`) already fix a page-table or mapping interface that 4.4 should adopt?
4. Is moving `sched/switch.c` and `sched_arch.c` into `kernel/arch/x86_64` acceptable to L04, and when?
5. Header naming: `ax/arch/*.h` + `ax/asm/*.h`, or something else L04 prefers?
6. i686 baseline CPU level (i586 with cmpxchg8b? i686 with PAE?) and its boot path: for Archie/Atlas.
7. Which arch comes second for validation: AArch64 `virt` (proposed) or i686?

## 10. Reconciliation with the W06 leak survey

Source: `docs/arch-leak-survey.md` on `agent/L14-W06` (9d11f63), taken on an older
snapshot (no `kernel/sched` yet). Its findings #1 to #3, #4, #9 to #13 agree with
sections 2 to 4 above. Items I had missed and now adopt:

* #5/#6/#7: `core/bootcheck.c` reads Limine structures and externs a symbol from
  `arch/x86_64/boot.c`; `ax/limine.h` sits in the generic include dir. Add to section 4.1:
  a protocol-neutral framebuffer accessor (`boot_get_framebuffer`) and move the vendored
  `limine.h` and the request blocks to `kernel/boot/limine/`, one file per boot protocol.
  Needs L04 and L06 agreement (they own `boot.c`).
* #8: `ax/types.h` hardcodes `usize`/`uintptr` to `u64` (wrong on i686); derive them from
  `__UINTPTR_TYPE__` etc. and size `%p` by `sizeof(void*)`. Not in my sections 2 to 4; add it
  to migration step 1 (it is outside `kernel/arch`, so no L04 sign-off needed).
* #9 to #12: build changes (`ARCH`, per-arch `KTARGET`/`KLINKER`/`KARCH_CFLAGS`, filtering
  `find` by arch). Agrees with section 3; W06's per-arch fragment wording is more precise.

Differences to settle:

* Naming: W06 proposes `arch_*` (matching the existing `arch_init()`), I propose `ax_arch_*`
  (matching the `ax_` prefix used elsewhere). Open question 8 for L04: pick one; the existing
  `arch_init()` stays as is either way.
* Console: W06 proposes a shared 16550 driver with a port-or-MMIO accessor, which I did not
  cover; it fits section 4.8 and I adopt it for x86-64 and i686.
* Order: W06 suggests build/types first, then hooks, then boot info, then console. I agree;
  it also keeps steps 1 and 5 free of `kernel/arch/x86_64` edits.
8. (new) `ax_arch_*` or `arch_*` prefix?

## 11. AArch64 input from W07 (agent/L14-W07, docs/arch-aarch64-notes.md, 5a937e8)

W07's notes mark each fact [verified] (run on Mother: QEMU virt DTB, firmware paths, clang
target accepted) or [spec] (from the Arm documents as W07 knows them, not checked). The
changes below inherit that status; none of the AArch64 behaviour is tested against a kernel.

Changes to sections 4 and 6 that I adopt:

1. MMU (4.4): replace the single `ax_arch_aspace_switch` with a split model. AArch64 has
   TTBR1 (kernel, shared) and TTBR0 (user, per process, with ASID) while x86 has one CR3
   with a shared upper half. Contract: `ax_arch_kernel_root_set()` (boot, once) and
   `ax_arch_user_root_switch(as)`; the x86 backend implements the first as a no-op beyond boot
   and the second as the CR3 load. TLB: add `ax_arch_tlb_flush_asid`. `AX_MAP_*` flags gain
   a cache attribute (normal, device, non-cacheable) that maps to MAIR indices on AArch64
   and PAT/PCD on x86 (replaces my ad hoc `NOCACHE`). W^X is policy in portable mm.
2. Caches (new 4.10): `ax_arch_dcache_clean/invalidate_range`, `ax_arch_icache_sync`. No-ops
   on x86; needed by the ELF loader (T008) and DMA drivers on AArch64.
3. Barriers (4.6): confirmed weak-model requirement; add `ax_mmio_read/write` (volatile access
   plus the barrier the arch needs). x86 plain loads/stores.
4. IRQ (4.3): GICv3 has SGI/PPI/SPI INTIDs, ack via `ICC_IAR1_EL1` and EOI with the INTID.
   Add `ax_arch_irq_ack()` returning the pending logical irq, and `ax_arch_irq_eoi(irq)`; the x86
   backend's ack is the vector from the ISR stub. Supports the logical-IRQ proposal (open
   question 2). Add IPI send (`ax_arch_ipi_send(cpu)`) when SMP starts.
5. Timer (4.7): add `ax_arch_timer_set_deadline(ns)` (one-shot, tickless capable). AArch64
   generic timer frequency comes from `CNTFRQ_EL0` or the DTB, never a constant.
6. CPU id (4.2): `ax_arch_cpu_id()` is dense 0..N-1 in portable code; the arch keeps the
   map from hardware id (LAPIC id, MPIDR Aff0..2) to it. Boot-info gets a CPU list with hw id.
7. Boot info (4.1): `dtb_phys` is needed (Limine DTB request exists in the vendored header);
   Limine's MP request also parks secondary cores on AArch64, so PSCI `CPU_ON` is not required
   for v1. Device addresses (PL011, GIC) come from the DTB, not constants.
8. Console (4.8): PL011 MMIO polled driver beside a 16550 driver with a port-or-MMIO accessor;
   `ax_arch_debug_exit` on AArch64 virt needs its own mechanism (PSCI SYSTEM_OFF; semihosting withdrawn, section 14);
   not decided here, the T004 harness owner (L08) must agree before it changes.
9. Build: `-mgeneral-regs-only -mno-outline-atomics -mcmodel=small` (W07: clang accepts them,
   object produced, real upper-half link not run, W07 item O5) in the AArch64 per-arch fragment.
   `.S` sources: `kernel/Makefile.inc` already collects `*.S` as `KASM` on main, so the `.S`
   point of W07's #12 only needs the per-arch filtering from section 3.

Still unknown, and design must not assume answers (W07's items): O1 Limine's AArch64 entry
state (needs PROTOCOL.md, not vendored; ask L06 to add it), O2 whether PL011 MMIO is mapped
at entry, O4 PSCI conduit beyond QEMU virt (read `method` from the DTB), O5 a real
upper-half AArch64 link. Closing O1 and O5 are preconditions for step 6 of section 6.

Section 9 additions: (9) who adds Limine PROTOCOL.md to `third_party/` (L06)? (10) DTB-first,
ACPI later for AArch64: confirm with Archie/Atlas.

### 11.1 Refinements from W07's review of section 11 (all [spec], none run)

* Item 4: `ax_arch_irq_ack()` may return "none" (GICv3 spurious INTIDs 1020 to 1023: no EOI
  is sent in that case). On x86 the ack is the vector from the ISR stub.
* Item 6: MPIDR affinity is Aff0 [7:0], Aff1 [15:8], Aff2 [23:16] and Aff3 [39:32]; the
  hardware-id to dense-cpu-id map uses Aff0..Aff3, not the whole register.
* Items 7/8: PSCI is not needed for CPU bringup (Limine parks the cores), but system off and
  reset (PSCI SYSTEM_OFF 0x84000008, SYSTEM_RESET 0x84000009) use it; the conduit (hvc or smc)
  comes from the DTB. Debug exit on AArch64: semihosting (withdrawn, see 14) would need a
  T004/L08 harness change; PSCI SYSTEM_OFF needs no extra flag. Neither is decided or run.
* Item 1: on AArch64, TTBR0 must be set to a valid empty table (or `TCR_EL1.EPD0` set) before
  userspace exists, because Limine's TTBR0 contents at entry are unknown (O1). The x86 "no-op
  beyond boot" for the kernel-root call stands.

## 12. i686 input from W08 (agent/L14-W08, docs/arch-i686-notes.md, 0ea376e)

W08 labels facts [verified] (checked on Mother: Limine 12.9.4 docs, vendored header, QEMU flags
parse) or [knowledge] (Intel SDM from memory, unchecked). No i686 kernel, build or boot has been
run by anyone. Changes to earlier sections that I adopt:

1. Boot (4.1): section 4.1 assumed Limine everywhere, which is wrong for i686. W08's evidence is that a 32-bit kernel boots via Multiboot2, not Limine (settled by W08's probe, see section 17: the spec says no IA-32 entry exists and a run confirmed it). So `struct ax_boot_info` must be
   filled by one boot file per protocol (`kernel/boot/limine/`, `kernel/boot/multiboot2/`) and
   must not assume a higher-half direct map (`hhdm_offset` becomes optional/0). Physical
   addresses in it are `uint64_t` everywhere (framebuffer may be above 4 GiB under PAE). `ax/limine.h`
   is not built for i686 (its response structs assume 64-bit pointers). The i686 `_start` is a
   32-bit assembly stub; boot info must be copied before its identity map is dropped.
   This answers open question 6 in part: the i686 entry path is a boot-protocol decision for
   L06 (question 11 below).
2. Types (new 4.11): `paddr_t = uint64_t` on every arch (PAE addresses exceed 32 bits);
   `uintptr_t/size_t` native width; fixed-width types for anything crossing disk, network or
   the syscall ABI; `time_t` and `off_t` 64-bit. printk must not take `%lx` for `u64` (breaks
   on ILP32): use a size modifier and a format attribute. This extends W06's finding #8.
3. MMU (4.4): no portable code may assume a direct map. Change `ax_phys_to_virt()` to apply only
   to memory flagged direct-mappable, and add `ax_kmap(pa)` / `ax_kunmap(va)` (no-ops on
   x86-64 and AArch64). T005 (L04) is written with x86-64 HHDM assumptions today, so this
   needs raising with L04 now. PAE is the only i686 paging mode (NX needs it; 8-byte entries
   shared with long mode); CPUs without PAE/NX halt with an explicit serial message. Temporary
   mapping windows replace a recursive page-table mapping everywhere.
4. Atomics (4.6): add `ax_atomic64_*` (CAS loop on `cmpxchg8b` on i686; plain on x86-64 and
   AArch64; spinlock fallback elsewhere). Plain 64-bit loads/stores are not atomic on i686. x86
   ordering is TSO, so x86-64 and i686 can share the barrier macros.
5. Trap frame and syscalls (4.3): accessors `ax_tf_ip/sp/set_retval/arg(n)`; the i686 frame has
   SS:ESP only on a privilege change. Syscall number table is per-arch data (e.g. `write` differs
   between i386 and x86-64). i686 entry is `int 0x80` first, `sysenter` later behind a stub page;
   64-bit arguments are split by a per-arch wrapper, not by syscall implementations. The register
   convention is L05's decision (T010), not fixed here. TLS: `ax_arch_user_ctx_set_tls` hides GDT
   descriptor + %gs vs FS_BASE. No IST on i686: double-fault stack needs a task gate.
6. Idle versus halt (4.2, corrected after W08's review): idle is `ax_arch_wait_for_irq`, `sti; hlt` as one
   sequence (avoids a lost wakeup). Panic and the `kmain` tail use `ax_arch_halt_forever`, which must be `cli; hlt`
   in a loop, otherwise any interrupt resumes it. My earlier text called the idle sequence `ax_arch_halt`; the two
   hooks are now separate, matching W06's findings #2/#3 and W06's draft.
7. Layout (section 3): add `kernel/arch/x86_common/` for code shared by x86-64 and i686 (PIC,
   LAPIC/IOAPIC, 16550 port driver, `cli/sti/hlt`, port I/O). W08 proposes it; L04 owns the APIC
   code, so this is a question for L04, not an edit. IDT gate sizes and trap frames stay per arch.
8. Build (section 3, 11): i686 needs `--target=i686-unknown-none-elf`, drop `-mno-red-zone` and
   `-mcmodel=kernel`, link at 0xC0000000 (3G/1G split). 64-bit division/shift helpers
   (`__udivdi3`, ...) will fail to link: either original implementations in `kernel/lib/` or
   linking compiler-rt/libgcc (open). Whether clang's i686 backend and `ld.lld` 32-bit output
   work on Mother is unchecked.
9. Tests: i686 is tested by legacy BIOS boot only; QEMU on Mother has no IA32 OVMF. CPU matrix
   proposed by W08: `qemu32` (expect the unsupported-CPU halt), `pentium3`, `coreduo`, `n270`,
   `max`; RAM sizes 128 M / 1 G / 4 G / 8 G to cover the highmem path.
10. Baseline (answers open question 6 for the design): an i686-class CPU with CMPXCHG8B, TSC, PAE and NX (PAE+NX means a Pentium 4 / Core class part; a Pentium Pro has PAE but no NX);
    compile with `-march=i686`. Needs a JJ decision via Archie because it drops Pentium M and older.

New questions for L14 to relay: (11) L06: confirm Multiboot2 for the i686 entry and who owns the
32-bit stub; (12) L04: `paddr_t` 64-bit and no direct-map assumption in T005, and shared
`kernel/arch/x86_common/`; (13) L05: syscall register convention and per-arch number tables;
(14) JJ via Archie: PAE+NX floor acceptable?; (15) libgcc/compiler-rt vs original 64-bit division helpers.

## 13. Build and test input from W09 (agent/L14-W09, docs/arch-build-test-plan.md)

W09 marks facts [ran] (commands run on Mother) versus proposals. All AArch64 and i686 compiler
flags are proposals; nothing has been linked or booted for either.

1. Build (section 3): a per-arch fragment `kernel/arch/<a>/Makefile.inc` setting `KTARGET`,
   `KARCH_CFLAGS`, `KARCH_ASFLAGS`, `KLINKER`, `KARCH_LDFLAGS`, included explicitly from
   `kernel/Makefile.inc` (the current glob only reaches one directory level, so it would not pick
   it up). `KSRC`/`KASM` keep only `kernel/arch/$(ARCH)`. The x86-only flags leave
   `KCFLAGS_BASE`. Per-arch build dir `build/$(ARCH)/`. `make ARCH=` and `CONFIG_ARCH` must be
   checked for agreement (a `config-check` target, L02), since `Kconfig` has no `choice`. These are
   L02/L06 changes; behaviour-preserving for x86-64, to be verified by diffing the real compile
   line before and after. Scripts that are x86-only today (`run-qemu.sh`, `mkiso.sh`,
   `tests/boot/*`, `guard.py` argv names, `make/targets.mk` exit status 33) need per-arch
   handling by their owners (L06, L08).
2. Compile-only gate (section 8 of this doc): must compile with `-c`, not `-fsyntax-only`. [ran]
   Top-level asm in `sched/switch.c` passes `-fsyntax-only` on aarch64 but fails `-c`, and
   `core/debug_exit.c` fails aarch64 even at `-fsyntax-only` (x86 asm constraint). Proposed
   script `scripts/check-arch-compile.sh` with a visible allowlist
   (`tests/arch/known-arch-bound.txt`, owner and exit condition per file), so the check cannot
   pass by skipping. Files to move behind hooks, confirmed by W09: `debug_exit.c`, `switch.c`,
   `sched_selftest.c` (rdmsr/outb; missing from my section 2 table, now listed), `panic.c`,
   `main.c`, `cpu.h`, `sched.h`. A link check asserting the ELF machine type per arch follows
   once a kernel links.
3. Exit signalling (corrects 4.8 and 11.1): do not use semihosting for guest exit (it gives the
   guest host file access). AArch64 tests use the serial `AXV-TEST` markers as the verdict plus PSCI
   SYSTEM_OFF for completion (QEMU exits 0, cannot encode a failure); `pvpanic-pci` with
   `-action panic=exit-failure` is a candidate failure signal, untried. i686 keeps
   `isa-debug-exit`. `ax_arch_debug_exit` on x86-64 must keep its current exit-code mapping. The
   harness change (`arch=` in case files, per-arch dispatch, longer TCG timeouts) is L08's.
4. Test tiers per arch (an arch is "supported" only when its tier-3 case passes): T0 compile-only,
   T1 link and ELF type, T2 boot to the banner, T3 the boot suite plus arch tests (traps,
   timer tick, interrupt controller, page-table smoke). AArch64 runs under TCG only (no KVM on an
   x86 host), so expect slower cases. An AArch64 `-kernel` direct boot on `virt` is a possible
   Limine-free T2 path (untried).
5. i686 boot remains an open question (Limine's support for 32-bit kernels is unverified),
   and no IA32 OVMF is installed, so only SeaBIOS boot is testable (agrees with section 12).

Update to the migration plan (section 6): step 5 (build) is the first thing a second arch needs
and also the first thing others can do without touching `kernel/arch/x86_64`; add the
compile-only gate (T0) at the same time so layering regressions fail fast.

## 14. L04's answers (relayed by L14) and corrections; these override sections 1 to 13

Source: L04's review of `agent/L14-W05` 7812c97, relayed by L14. Answers 6 and 7 are L04's view
only; the decision belongs to Archie/Atlas/JJ.

| Q | Answer |
|---|---|
| 1 trapframe | Opaque `struct ax_trapframe` with accessors: YES. `struct ax_regs` stays as the x86-64 name/alias during migration (176 bytes, coupled to `isr.S`; sched/switch, exceptions and the page-fault path use it). Accessors only for what portable code needs: ip, sp, from_user, syscall args, vector/cause. |
| 2 IRQ numbering | Logical IRQ numbers in the portable API: YES. x86 maps irq to vector inside its backend (`ax_irq_alloc_vector`); `ax_irq_request_isa` stays x86-only; keep the frame-returning handler form the scheduler needs. Exception classes as an enum instead of raw vectors 0..31: YES (`exception.h:24` hooks are keyed by raw vector, W06). |
| 3 MM | Do not redesign MM. T005 fixes the interfaces; adopt them in 4.4 in place of my names: `AX_MAP_*` flags, `ax_map/ax_unmap/ax_protect/ax_translate`, `ax_aspace_*`, `ax_page_alloc`, `uint64_t` physical addresses everywhere, and common code uses `ax_phys_to_virt()`, `ax_phys_map_ro()`, `ax_mmio_map()`, never hhdm+phys. Not portable today and belong under arch: page-table format (`kernel/mm/pte.c`, `walk.c`, x86-64 4-level), PAT/NX/WP init (`mm_cpu.c`), layout constants in `ax/paging.h` (`AX_MMIO_BASE`, kstack arena, kernel base). The split happens only after T005 is merged. My `ax_arch_map/aspace_*` names in 4.4, the kernel-root/user-root split (11) and `ax_kmap` (12) are therefore proposals to reconcile with T005 after it lands, not new interfaces to implement. |
| 4 moving `sched/switch.c` | Acceptable in step 4 (L05 owns it), only after L04's combo (`agent/L04-combo` 93a6d9f) and its follow-up queue (page fault, PAT, FPU/SSE init, delay, ACPI finder) are merged. Until then nothing under `kernel/arch/x86_64` or `kernel/mm` is touched. |
| 5, 8 naming | `ax/arch/*.h` for the contract, `ax/asm/*.h` for per-arch private headers; new contract functions use the `ax_arch_` prefix; existing `arch_init()` stays. (W06 agrees: `sched.h:80,87` already say `ax_arch_get_fs_base`.) |
| 6 i686 | L04's view: i686 via multiboot2 plausible. Floor and boot path remain Archie/Atlas/JJ decisions. |
| 7 second arch | L04's view: AArch64 `virt` as the second validation arch. |
| 7 (finding 7) boot.c split | Agreed in principle, but L06 owns `boot.c`. |

Corrections from W06's rev 2 survey (on main 7467771), applied above: `ax/time.h` no longer exists;
missing leak rows `sched_selftest.c` (rdmsr/wrmsr of FS base, outb, `cli; hlt`), `bootcheck.c` Limine
externs, `limine.h` location, `abi_types.h`/`syscall.h` x86-64 numbering; section 5 listed files that
are not on main (fixed in place).

Scope of the first change set, per W06's draft (`docs/arch-interface-draft.md` on `agent/L14-W06`): extend
the existing `ax/arch.h` first, with only hooks that have a real caller today (irq save/restore,
wait-for-irq, halt-forever, early console, debug exit, cpu id), and split into `ax/arch/*.h` when the
file passes about 150 lines or when MMU/atomics land. I agree with that scope: it is where the
contract gets exercised without guessing. Section 4's wider contract (MMU, atomics, timers, context)
stays the target and is built only as T005/T006/T008 land. W06's draft puts the x86 implementation in
`kernel/arch/x86_64`, so it needs L04's agreement and waits for the queue in row 4.

Withdrawn: semihosting for AArch64 guest exit (guest could open host files, defeating the disk guard;
W09). Use serial markers plus PSCI SYSTEM_OFF (section 13, item 3). `guard.py` has no per-arch whitelist
(W09's correction); only `run-qemu.sh` does.

## 15. L04's answers to questions 12 and 15 (relayed by L14)

* 12 (physical addresses, direct map, x86_common):
  * Physical addresses are 64-bit everywhere. Today `pmm`, `memmap` and `mmio` already use
    `uint64_t`, so a `typedef uint64_t paddr_t` can be added later with no behaviour change.
  * Common code assumes no direct map: it uses only `ax_phys_to_virt`, `ax_phys_map_ro` and
    `ax_mmio_map`. This supersedes my `ax_kmap/ax_kunmap` proposal in section 12 item 3; whether
    i686 highmem needs a temporary-mapping call is decided when an i686 MM exists, behind these
    three calls.
  * `kernel/arch/x86_common/` is a good idea. Shared: PIC, LAPIC, IOAPIC, PIT, TSC, HPET,
    ACPI/MADT, port I/O. GDT/IDT differ on i686 and stay per arch. The decision and the exact file
    list wait until L04's combo and follow-up queue are merged, because half those files are in
    flight. Nothing is moved before then.
* 15 (64-bit division): kernel code does u64 divide and multiply today (time/refclk math, pmm
  statistics, `lapic_timer` calibration, TSC/PIT calibration). Design rule: common code does not use raw
  u64 division or modulo; it calls `ax_div_u64()`-style helpers (`ax_div_u64`, `ax_mod_u64`, and a
  multiply-then-divide helper for scaling), provided by one small set in `kernel/lib` owned by L06. On
  x86-64 and AArch64 they compile to the native instruction; on i686 they replace the
  `__udivdi3`/`__umoddi3` calls, so no libgcc or compiler-rt link is needed. The exact helper
  names and signatures are L06's to fix; the compile-only gate (section 13) can later flag raw u64
  division in portable code on the i686 target.

Still open after this section: 9 Limine PROTOCOL.md (L06), 10 AArch64 DTB-first (Archie/Atlas),
11 i686 Multiboot2 entry owner (L06/Archie), 13 syscall register convention (L05), 14 PAE+NX floor (JJ).

## 16. Trap-frame accessors for syscalls and signals (L05's answer to question 13)

Sources, read only via `git show`: `docs/USER-REGS-DESIGN.md` (`agent/L05-W12-clean` 034b1e3, approved in
principle by L05, NOT implemented) and `docs/SIGNALS-DESIGN.md` sections 2.4, 2.5 and 8 (`agent/L05-W11-sig`).
`struct ax_user_regs` has the same 176-byte layout as L04's `struct ax_regs`, pinned in `regs_layout.h`
(`agent/L04-W02` 24ea942, `kernel/include/ax/regs_layout.h`, read directly: `AX_REGS_SIZE` 176, offsets r15 0, r14 8, r13 16, r12 24, r11 32, r10 40, r9 48, r8 56, rbp 64, rdi 72, rsi 80, rdx 88, rcx 96, rbx 104, rax 112, vector 120, error_code 128, rip 136, cs 144, rflags 152, rsp 160, ss 168, each pinned by `_Static_assert` against `struct ax_regs`; matches the field order and size used in this section. Its header comment also says the SYSCALL entry builds this same frame with vector 0x100, consistent with W12's design. Verified by reading the source only; I did not compile it). Everything below is design: no code, and nothing
in `kernel/sched`, syscall, usermode, proc or exec code is touched.

### 16.1 The accessor list

`tf` is `struct ax_trapframe *` (section 14). On x86-64, `struct ax_regs` stays the name and `ax_trapframe` is
an alias; `struct ax_user_regs` is the same layout for the user-mode case. Portable code (signals, syscall
dispatch, fork/exec) calls only these.

| # | Operation | Proposed signature | x86-64 (from W12/W11 designs) |
|---|---|---|---|
| 1 | syscall number | `uint64_t ax_tf_syscall_nr(const tf *)` | `ax_regs_orig_rax(r)`: the full 64-bit value kept in `error_code` for a SYSCALL entry, else `(uint64_t)-1` |
| 2 | args 0..5 by index | `uint64_t ax_tf_syscall_arg(const tf *, unsigned i)`, `i` 0..5 | rdi, rsi, rdx, r10, r8, r9 |
| 3 | set return value | `void ax_tf_set_retval(tf *, int64_t v)` | `r->rax = v` |
| 4 | user ip and sp | `uintptr_t ax_tf_ip(const tf *)`, `ax_tf_sp(const tf *)`, `void ax_tf_set_ip(tf *, uintptr_t)`, `ax_tf_set_sp(tf *, uintptr_t)` | rip, rsp |
| 5 | is-syscall-frame predicate | `int ax_tf_is_syscall(const tf *)` | `ax_regs_is_syscall(r)`: `vector == AX_VEC_SYSCALL (0x100)` |
| 6 | restart | `void ax_tf_syscall_restart(tf *)`; only valid if `ax_tf_is_syscall` | `rip -= 2` (length of `syscall`) and `rax = orig_rax` (SIGNALS 2.5) |
| 7 | set-handler-entry args | `void ax_tf_set_handler_entry(tf *, uintptr_t ip, uintptr_t sp, uint64_t a0, uint64_t a1, uint64_t a2)` | rip = ip, rsp = sp, rdi = a0, rsi = a1, rdx = a2, rax = 0, DF cleared in rflags |

Notes:
* x86-64 names in the W12/W11 designs (`ax_regs_is_syscall`, `ax_regs_orig_rax`) can stay as aliases of
  rows 5 and 1, so nobody has to rename code in flight. Renaming is mechanical and later.
* Row 3 sets the register only. W12's `AX_SYSRET_NOWRITE` (`INT64_MIN`, "regs fully replaced by execve or
  rt_sigreturn, do not write rax") is an in-band sentinel that fits a 64-bit return register but not a 32-bit one.
  Keep it as a dispatcher-internal flag: the dispatcher decides whether to call `ax_tf_set_retval`.
* Row 6 includes restoring the original syscall number or argument into the return register, because
  on every arch the return value occupies a register the restarted call must see unchanged (x86-64: rax holds the
  number; AArch64: x0 holds arg 0).
* Row 7 does not write the user stack. Building the signal frame (`ucontext`, `siginfo`, fpstate) is a separate
  arch function (16.3); the accessor only sets registers after the frame exists.
* Separate from this list and unchanged from section 4.3: `ax_tf_from_user`, `ax_tf_vector` (cause),
  `ax_dump_regs`, which L04 asked for.
* L05 asked for these seven operations exactly; I did not add others. Anything else the signal or fork code
  wants (full register copy for fork, restoring a full register set in rt_sigreturn) goes through the opaque
  type's whole-frame copy (`*child = *parent`, same size per arch) and the per-arch sigframe functions, not more field accessors.

### 16.2 What maps per arch (AArch64 and i686 are proposals; nothing run)

| # | AArch64 | i686 |
|---|---|---|
| 1 | x8. Not in the hardware frame after the call: the entry code must store it in a frame slot (Linux keeps `syscallno`); `-1` for non-syscall frames | eax at entry; saved as `orig_eax` |
| 2 | x0..x5 | ebx, ecx, edx, esi, edi, ebp ([open], L05 decides, W08's proposal). 64-bit arguments take two registers, so a per-arch wrapper joins them; the accessor returns a zero-extended native word |
| 3 | x0 | eax. `int64_t` does not fit: low word only, errno range test is on the native `long` (`-4095..-1`) |
| 4 | pc (ELR_EL1), SP_EL0 | eip, user esp (saved only on a privilege change, which a user-mode frame always has) |
| 5 | No vector number: the entry path records "this is an SVC from EL0" (ESR_EL1 EC = 0x15) in the frame | `int 0x80`: vector 0x80; `sysenter`: a flag set by that entry path |
| 6 | pc -= 4 (the `svc` length) and x0 = original x0, which must be saved because x0 carries the return value | eip -= 2 for `int 0x80`. For `sysenter` Linux returns through a stub page and restart needs the stub address, not eip - 2 ([knowledge], not verified here) |
| 7 | x0, x1, x2, pc, sp; the return address is placed in x30 (LR), not on the stack; PSTATE flags sanitised | eip, esp, args are pushed on the user stack in the i386 convention, not registers |

### 16.3 What does not map (and is therefore arch code, not an accessor)

* Frame layout and size. 176 bytes with `vector`/`error_code` is x86-64 only. W12's invariant becomes
  "the user frame sits at `kstack_top - sizeof(frame)` with 16-byte alignment"; the size is arch-defined. On
  AArch64 the frame holds x0..x30, sp, pc, pstate plus the saved syscall number and original x0; it is
  larger than 176 bytes. No portable code may use the number 176 (`ax_user_regs` and `regs_layout.h` stay x86-64).
* Reusing `error_code` for the syscall number is an x86-64 convention (W12 section 2). The accessors hide it.
* `ax_user_return` is portable in name only. The sanitising (cs/ss/rflags masks) and the SYSRET versus IRETQ
  choice (`rcx == rip && r11 == rflags`, canonical rip) are x86-64; AArch64 returns with `eret` and sanitises
  PSTATE (EL0t, no mask bits), i686 chooses between `iret` and `sysexit`. Rewriting ip for restart or handler
  entry forces the general path on x86-64 automatically (W12 11g); each arch owns that rule.
* `swapgs` (GS invariant, W12 section 5) is x86-64; i686 and AArch64 use other mechanisms for the per-CPU pointer
  and user TLS (`TPIDR_EL0`, a GDT descriptor).
* The signal frame. SIGNALS 2.4 writes the Linux x86-64 `rt_sigframe` (ucontext gregs, siginfo, 512-byte FXSAVE
  fpstate, `sa_restorer` as the pushed return address, 16-byte rule at `rsp + 8`, skipping the 128-byte red zone).
  AArch64 has its own sigcontext/`fpsimd` records, no red zone, and returns via x30; i686 has its own layout
  and no red zone. Proposal: a per-arch `ax_arch_sigframe_build(tf, handler info)` and
  `ax_arch_sigreturn(tf)` own the frame and the register restore; portable signal code keeps masks, queues, default
  actions and the non-sleeping user copy rule. W11 owns the portable half, so this is a question to L05, not a change.
* FPU state in the frame: eager FXSAVE/FXRSTOR (SIGNALS/W12 9) is x86; the arch layer needs
  `ax_arch_fpu_save/restore` on the per-thread context (section 4.5) with an arch-sized area.
* `AX_SYSRET_NOWRITE` as an `INT64_MIN` sentinel (above).

### 16.3a L05's answers to the 16.3 items (relayed by L14; from L05's designs, nothing implemented or QEMU-tested)

| 16.3 item | L05's answer |
|---|---|
| Frame size and layout | Arch-defined size is fine. Vector 0x100 plus `error_code` carrying the syscall number is an x86-64-specific trick. The PORTABLE interface is the accessor set only (nr, arg(i), set_ret, ip, sp, is_syscall, restart, set_entry); no generic code touches frame fields. |
| `ax_user_return` sanitising, SYSRET/IRETQ | Arch-private. Contract: "returns to user with a sanitised frame, never trusts user-controlled privileged bits". |
| `swapgs` | Arch-private. Still unverified by a ring-3 interrupt test. |
| Signal frame | A per-arch sigframe build and sigreturn is acceptable and expected. The generic side (mask, pending, sigaltstack, restart decision) stays in `kernel/proc`; the arch side builds and parses the frame on the user stack and restores registers and FPU. x86-64 keeps the Linux layout because musl's sigreturn/restorer expects it. |
| FPU area | Arch-defined size and alignment, owned by sched (512-byte FXSAVE now; XSAVE later would change it). Generic code only calls save/restore/reset/clone hooks. |
| `AX_SYSRET_NOWRITE` | Dispatcher-internal. Agreed. Internal restart codes live in `kernel/include/ax/errno_internal.h` (arch-neutral). |
| AArch64 restart needs original x0 | Correct. Added as an arch hook below. |

Arch hook added to 16.3 (answer 7): `ax_arch_tf_save_orig_arg0(tf)` / "orig arg0 saved in frame": on entry
the arch stores the original first argument where `ax_tf_syscall_restart` can restore it. On x86-64 it is
a no-op (rdi is not clobbered by the return value, only rax is); on AArch64 it saves x0 before the return value
overwrites it; on i686 the same question applies to the first argument register chosen by L05.

The FPU hooks named by L05 (save, restore, reset, clone) refine the `ax_arch_fpu_save/restore` mentioned
in 4.5 and 16.3: add reset (fresh state, W12's `ax_fpu_fresh_state` on x86-64) and clone (fork).

### 16.4 Later step, proposed and not now: per-arch Linux syscall and errno tables

Today `kernel/include/ax/syscall.h` is x86-64: the `AX_LINUX_SYSCALLS(X)` list uses x86-64 numbers and is
checked against the host's Linux headers by `userspace/tests/abi-check`. Proposal for a later step, after T014's
design and after the `ax_user_regs` round:
1. Keep one portable list of syscall names the kernel implements; move the number for each name into a
   per-arch header (`ax/asm/syscall_nr.h`). The native range 4096..8191 stays identical on every arch.
2. AArch64 uses the generic Linux numbering, not the x86-64 one, and several x86-64 calls do not exist there
   (e.g. `open`, `stat`, `fork`, `pipe`, `dup2`; userspace uses `openat`, `newfstatat`, `clone`, `pipe2`, `dup3`).
   The design must say which subset each arch exposes. Examples of differing numbers, from my memory of the Linux
   tables and NOT verified in this session: `write` is 1 on x86-64, 4 on i386, 64 on AArch64.
3. errno values are shared across x86-64, i386 and AArch64 in Linux's generic table; the per-arch errno file is
   needed only if a target deviates. Verify with an executable test like `abi-check`, against each arch's Linux
   headers, before claiming compatibility. The AArch64 and i686 versions of that test cannot run on the host
   without that arch's headers and a run environment; say so in the test, do not skip silently.
4. The `AX_SYSCALL_MAX_ARGS 6` and `AX_MAX_ERRNO 4095` constants hold for all three; the register order does not (16.2 row 2).

### 16.5 Ordering constraints from L05 (hard rules, recorded)

* Nothing under `kernel/sched` or in the syscall, usermode, proc or exec code is touched now.
* Moving `sched/switch.c` under `kernel/arch` (migration step 4) needs a new request to L05, made only after the
  `ax_user_regs` round (W12, then W10 and W11) and the FPU change have merged. L05's W08 owns that file.
  This is in addition to L04's condition in section 14 (L04's combo and follow-up queue merged first).

## 17. L06's answers (9, 11), sequencing and acceptance rules (relayed by L14)

Answers
* 9: Limine `PROTOCOL.md` will be vendored as `third_party/limine-protocol/PROTOCOL.md` from the pinned commit
  `877c2d4c`, under the Q93 rules. L06 will give L14 the hash when it is on `agent/L06`; then W07 can close
  AArch64 item O1 (entry state). Until then O1 stays open and nothing depends on it.
* 11: Agreed in principle that Limine cannot start a 32-bit kernel, so i686 boots via Multiboot2 (or
  another protocol). L06 owns the boot protocol and any Multiboot2 entry. Design only: nothing is scheduled until W08's
  QEMU evidence and Archie's priority.
* Finding 7 (`boot.c` split): agreed, but only after L04's combo and L06's pending items are on `main`.
  `boot.h` and `boot_requests.h` stay the single interface, both firmwares (UEFI and BIOS) keep booting, and the
  Limine requests section ordering that W01's linker ASSERTs check is preserved.

Sequence (this replaces the "migration plan" ordering in section 6 where they differ)
1. L04's combo (`agent/L04-combo`) and its follow-up queue merge to `main`.
2. L06's integration branch.
3. My arch hooks, as diffs against that branch, each one reviewed by the owner of the file it touches.
Plus, from other owners: no sched/syscall/usermode/proc/exec edits and the `sched/switch.c` move needs a
new ask to L05 after the `ax_user_regs` round and the FPU change (section 16.5); `x86_common` file list is
decided after step 1 (section 15). Until each step's precondition is on `main`, no code is written.

Acceptance rules for any arch hook change that reaches code
* Hooks must be real: built into the kernel and booted, on UEFI and on BIOS, with the test suite finishing
  with exit status 33. A scratch Makefile check or a compile-only check is useful but is not acceptance.
* `panic.c` / `main.c` `cli`/`hlt` through `ax_arch_*` hooks, and a serial/early-console hook, are acceptable
  in that form.
* `ARCH` selection and `KSRC` glob edits in `kernel/Makefile.inc` go through L06 and L02 together, in one
  commit, with `make test` passing.
* `ax_arch_debug_exit` keeps the mapping exactly: `AX_EXIT_PASS` 0x10 to host status 33 and `AX_EXIT_FAIL` 0x11 to 35.
* The compile-only gate of section 13 is an extra layering check, not a replacement for any of the above.
* No history rewrites; no change under `kernel/arch/x86_64` before step 1 above is on `main` and L04 agrees to the specific diff.

### 17.1 Item 9 and 11 closed: Limine PROTOCOL.md vendored, i686 evidence

* L06 vendored `third_party/limine-protocol/PROTOCOL.md` on `agent/L06` (a3a134f, pinned upstream 877c2d4c).
  I checked the checksum of the blob at that commit: sha256 `3e702cd9...fd08f68`, the same value L14 relayed
  (`git show agent/L06:third_party/limine-protocol/PROTOCOL.md | sha256sum`). Questions 9 and 11 are answered.
* i686: PROTOCOL.md has no IA-32 entry; the x86 entry is already 64-bit and the executable is loaded at or above
  `0xffffffff80000000` (L14's summary, consistent with the "Caching" section I read). So i686 boots via Multiboot2
  or another protocol; L06 owns that entry. W08 also ran a probe (`agent/L14-W08` c0ad127, notes section 12):
  Limine 12.9.4's `limine` protocol rejected a 32-bit ELF ("Not an x86-64 ELF file"), and `multiboot2` booted a
  32-bit probe in `qemu-system-i386` (BIOS) with EAX=0x36d76289. That is W08's run, not mine. Still untested: IA-32 UEFI,
  Multiboot2 memory-map and framebuffer tags. W08 also reports clang i686 plus `ld.lld -m elf_i386` link a 32-bit
  probe on Mother; a higher-half link, `-mcmodel=kernel` rejection and 64-bit division helpers remain untested.
* AArch64 entry state, from the PROTOCOL.md I read (aarch64 sections, base revision lines):
  * Entry is little-endian AArch64, MMU on, all of `PSTATE.{D,A,I,F}` masked; for base revision 6 or later the
    executable is entered at EL2 with VHE if the bootloader is at EL2 and VHE is supported, otherwise at EL1,
    never at EL2 without VHE. For revisions below 6 it is always EL1. The kernel is loaded at or above
    `0xffffffff80000000`.
  * Base revision 0: `TTBR0_EL1` points to bootloader identity-mapping tables; from base revision 1 it is unspecified
    and the kernel may use it. This agrees with W07's point (item e in 11.1) that `TTBR0` must be set to a valid empty
    table or `EPD0` set before userspace.
  * Base revision 4 or later: `MAIR_EL1.Attr0` is `0xff` (Normal write-back) and `Attr1` is the framebuffer's type;
    other entries unused. Base revision 6: FP/SIMD/SVE disabled at entry (`CPACR_EL1` = 0).
  * Consequence for the design: W07's v1 rule "require EL1 and panic at EL2" is wrong if we request base
    revision 6, because an EL2+VHE entry is then legal. Either pin a base revision below 6 (always EL1) or support
    EL2+VHE. That is a decision for L04/L06 and W07; I only flag it. W07 and W08 are re-verifying their entry-state
    claims against the file; this section refers to their updated notes (`agent/L14-W07`, `agent/L14-W08`) for the
    authoritative version, and where they differ from this summary, theirs wins.

## 18. AArch64 entry state and the EL decision (W07, `agent/L14-W07` b4eedde, notes sections 12 and 13)

W07 read the vendored `PROTOCOL.md` (sha256 verified, line numbers in their table) and settled the EL question.
Its tables are the authoritative text; this section only records what the isolation layer takes from it. Facts
come from the spec text; nothing was run on an AArch64 kernel. This amends 4.8, 11 item 8 and 17.1.

1. EL decision, for L04 and L06 to decide (not decided here). W07 recommends option A: the AArch64 build
   requests base revision 5 (EL1 always), keeps an EL1-only rule with a `CurrentEL` check that halts with a serial
   message otherwise, and re-initialises `VBAR_EL1`, `CPACR_EL1`, `TCR_EL1` and its own `MAIR_EL1` entries instead
   of trusting the entry state. Option B (revision 6, support EL2 with VHE) only if a hypervisor role is planned.
   W07's earlier "panic at EL2" rule is withdrawn (it only made sense with option A). See W07's section 13 for the table of costs.
   My flag in 17.1 is resolved by this recommendation, pending L04/L06.
2. Early console (amends 4.8): PL011 is not mapped at entry. The AArch64 `ax_arch_early_console_init` cannot assume
   MMIO works before the kernel has built a device mapping, so it must set up a mapping for the UART page with its
   own `MAIR_EL1` attribute (a device-nGnRnE index, Attr2 or higher; Attr0 and Attr1 are taken by Limine at
   revision 4 or later). W07 suggests identity-mapping the UART page in a kernel-owned `TTBR0` table. x86 differs: COM1 is
   port I/O and always reachable. Hence the early-console hook contract is "usable once the arch's own early
   mapping is in place", and the arch owns that bootstrap (W07 section 12, consequence 3).
3. Boot protocol revision is per arch. Corrected after L06's answer (relayed by L14): `boot.c` requests base revision 4
   now (`LIMINE_BASE_REVISION(4)` at `kernel/arch/x86_64/boot.c:18`, I checked `main` (line 17) and `agent/L06` (line 18): both say 4; the "revision 3" in the first
   version of this section came from W07's and W08's earlier notes, which were written against a stale checkout). L06 reports Limine 12.9.4 confirmed on UEFI and BIOS and L06-W02 also
   booted revisions 5 and 6 on x86-64. L06 accepted W07's option A as the plan of record for the design (revision 5, EL1
   only, kernel builds its own tables for the PL011 and for SMP); the actual revision is decided with L04 when AArch64
   bring-up is scheduled. The base revision becomes a constant in the arch directory, and AArch64 gets its own
   `boot.c`. The installed Limine package has `BOOTAA64.EFI`, `BOOTIA32.EFI` and others under `/usr/share/limine/`;
   none of them was booted. W07 is updating its notes with the same facts; they win if they differ.
4. SMP (W07 consequence 4): before revision 6, Limine's tables are Outer Shareable. The kernel must build its own
   tables (Inner Shareable, own `TCR_EL1`) and switch `TTBR1_EL1` once the PMM exists (T005) rather than extend Limine's.
   Secondary CPUs arrive with `X0` pointing at their `limine_mp_info` and the same register state as the boot CPU, so
   PSCI is not needed to start them; `ax_arch_cpu_id` maps from the already-masked `mpidr`.
5. Status labels: W07 keeps item sections 1 to 11 marked [spec] for Arm-architecture facts (GICv3, generic timer,
   descriptor bits, PSCI function IDs): these are from the Arm documents as W07 knows them, not checked against
   the documents or run. Only the Limine entry-state table (their section 12) is verified against the spec text.
   Treat everything in sections 11 and 11.1 above that is not from PROTOCOL.md the same way.
