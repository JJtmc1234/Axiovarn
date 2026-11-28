<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Arch interface draft: ax/arch.h text and Makefile ARCH fragment (T013, design only)

Author: L14-W06, for L14. Companion to `docs/arch-leak-survey.md` (rev 2) and W05's
`docs/arch-isolation-design.md` (e99a56c). One proposal, not two: this draft implements W05's contract
for migration steps 1, 2 and 5 only, and settles the open naming question. Based on main 7467771.
Nothing here is applied. L04 has frozen `kernel/arch/x86_64` and `kernel/mm` until its combo and follow-up queue merge, so all x86 implementation text below is proposal only until then. The AArch64 exit mechanism is undecided (semihosting withdrawn); only the x86 isa-debug-exit mapping is a requirement. No file under `kernel/` or any Makefile was edited. `kernel/arch/` is L04's;
`Makefile`/`kernel/Makefile.inc` are L02's/L06's.

## 0. Decisions proposed (to settle with W05 and L14)

1. **Prefix `ax_arch_`** (W05's open question 8). Evidence: `kernel/include/ax/sched.h:80,87` already name
   `ax_arch_get_fs_base` and `ax_arch_set_fs_base`; every other kernel symbol is `ax_*`. `arch_init()` stays
   as it is (existing, L04), so the one unprefixed name is the exception and is left alone.
2. **One header at first.** Extend the existing `kernel/include/ax/arch.h` (owner L04-W14) rather than add
   `ax/arch/*.h` now. W05's per-area split (`boot.h`, `cpu.h`, `trap.h`, `mmu.h`...) is right once the file exceeds
   about 150 lines or when mmu/atomics land; the function names do not change when it is split.
3. **Scope of this draft:** only hooks with a real caller outside arch today (survey findings 1 to 3, 6, 11, 12).
   MMU, atomics, timers stay in W05's document until T005/T006 are merged. No speculative hooks.

## 1. Text for `kernel/include/ax/arch.h` (appended below the existing `arch_init`)

```c
/* ---- Architecture contract (portable code may call these; each arch implements them) ----
 * Portable code under kernel/core, sched, mm, fs, lib never contains inline asm, port I/O, MSRs,
 * control registers or arch headers. It calls the functions below. Implementations live in
 * kernel/arch/<ARCH>/. In AX_HOST_TEST builds the host stubs in tests/ provide them.
 * Naming: ax_arch_*. Existing: arch_init() above. */
#include <stdint.h>
#include <ax/types.h>      /* AX_NORETURN */

/* Interrupts of the current CPU. flags is opaque: never inspect its bits. */
typedef unsigned long ax_irqflags_t;
ax_irqflags_t ax_arch_irq_save(void);               /* disable, return previous state */
void          ax_arch_irq_restore(ax_irqflags_t f); /* re-enable only if they were enabled */
void          ax_arch_irq_disable(void);
void          ax_arch_irq_enable(void);

/* Sleep until an interrupt arrives. Called with interrupts disabled; returns with them disabled
 * (x86-64: "sti; hlt; cli", the current ax_sched_halt, sched.h:144). */
void          ax_arch_wait_for_irq(void);

/* Stop this CPU for good: interrupts off, wait forever. Used by ax_panic and the kmain tail. */
void          ax_arch_halt_forever(void) AX_NORETURN;

/* Polled early console. Usable before any allocator or interrupt setup, any context.
 * x86-64: 16550 COM1 by port I/O. AArch64: PL011 MMIO. serial.h wraps this. */
void          ax_arch_early_console_init(void);
void          ax_arch_early_console_putc(char c);

/* Test harness exit. Does not return. x86-64: QEMU isa-debug-exit port 0xf4 (status (code<<1)|1);
 * must keep AX_EXIT_PASS=0x10 and AX_EXIT_FAIL=0x11 (host status 33 and 35), T004 depends on it. */
void          ax_arch_debug_exit(int code) AX_NORETURN;

/* Logical CPU number, 0 on the boot CPU, 0 always until SMP exists. */
unsigned      ax_arch_cpu_id(void);
```

Not included on purpose: `ax_arch_cycles` (no portable caller yet), `ax_trapframe` and IRQ/vector API (needs
L04's decision on W05's open questions 1 and 2), context switch (needs the `struct ax_thread` change, finding 7).

### 1.1 x86-64 implementation text (lives in `kernel/arch/x86_64/`, needs L04's agreement)

```c
/* kernel/arch/x86_64/include/ax/asm/irq.h, included by arch.h through a small shim, or compiled in cpu.c */
static inline ax_irqflags_t ax_arch_irq_save(void)
{ ax_irqflags_t f; __asm__ volatile("pushfq; cli; popq %0" : "=r"(f) : : "memory"); return f; }
static inline void ax_arch_irq_restore(ax_irqflags_t f)
{ if (f & (1UL << 9)) __asm__ volatile("sti" : : : "memory"); }      /* RFLAGS.IF */
static inline void ax_arch_wait_for_irq(void) { __asm__ volatile("sti; hlt; cli" : : : "memory"); }
```
This is the body of today's `ax_sched_irq_save/restore/halt` (`sched.h:141-144`) with `0x200` named as the IF bit.
Behaviour is identical. `ax_arch_halt_forever` is `ax_arch_irq_disable(); for (;;) hlt;`, which is what `panic.c:23,30`
and `boot.c:52` do separately today. `ax_arch_debug_exit` is the body of `core/debug_exit.c:5-7` moved into arch.

If these stay `static inline` in a header, `arch.h` needs a documented include of the arch header (`-I` from the ARCH
fragment below puts `kernel/arch/$(ARCH)/include` on the path). If L04 prefers out-of-line functions, the cost is a
call per irq save/restore; the contract text above does not change.

### 1.2 Boot-info additions (`kernel/include/ax/boot.h`, owner L06-W02), to remove the Limine externs in `bootcheck.c`

```c
enum ax_firmware { AX_FW_UNKNOWN = 0, AX_FW_BIOS, AX_FW_UEFI32, AX_FW_UEFI64 };
enum ax_firmware ax_boot_firmware(void);

struct ax_boot_fb { uint64_t phys; uint32_t width, height, pitch, bpp; };  /* phys = framebuffer address as physical */
bool ax_boot_framebuffer(struct ax_boot_fb *out);    /* false if none; out untouched */

/* in struct ax_boot_info: */  uint64_t dtb_phys;    /* device tree blob, 0 if none (AArch64) */
```
`bootcheck.c:12-13,17-26,84-96` then use only these and drop `#include <ax/limine.h>`. The `phys` field needs a
check in the implementation: Limine gives a virtual address (`fb->address`), the contract says physical, so
`boot.c` must subtract `hhdm_offset` as it already does for the RSDP (`boot.h:14-16`). Not verified by me.

### 1.3 Old name to new name (mechanical, behaviour unchanged)

| Old | New | Files that change |
|---|---|---|
| `ax_sched_irq_save/restore` | `ax_arch_irq_save/restore` (keep the old names as one-line wrappers first) | `sched.h:134-145`, 9 call sites in `sched/sched.c` |
| `ax_sched_halt` | `ax_arch_wait_for_irq` | `sched.h:144`, `sched.c:226,234` |
| `__asm__("cli")` / `hlt` | `ax_arch_irq_disable` / `ax_arch_halt_forever` | `core/panic.c:23,30`, `core/main.c:14` |
| `ax_debug_exit` body | calls `ax_arch_debug_exit` | `core/debug_exit.c` |
| `serial_init/putc/puts` | wrappers over `ax_arch_early_console_*` | `serial.h`, `arch/x86_64/serial.c` |

## 2. Makefile ARCH fragment

Changes are to `kernel/Makefile.inc` (L06-W01 wrote it, L02 owns the top Makefile). Not edited here.

New file `kernel/arch/x86_64/arch.mk` (one per arch; named `arch.mk`, not `Makefile.inc`, so the existing glob at
`Makefile.inc:34` does not also pick it up):
```make
# kernel/arch/x86_64/arch.mk
KTARGET      := x86_64-unknown-none-elf
KARCH_CFLAGS := -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel
```
and later, for AArch64:
```make
KTARGET      := aarch64-unknown-none-elf
KARCH_CFLAGS := -mgeneral-regs-only -mno-outline-atomics
```

Edits to `kernel/Makefile.inc`:
```make
ARCH       ?= x86_64
include $(KERNEL_DIR)/arch/$(ARCH)/arch.mk          # must exist: unknown ARCH fails with a clear make error
KLINKER    ?= $(KERNEL_DIR)/arch/$(ARCH)/linker.ld  # was :8, hardcoded x86_64
# :20 `KTARGET ?= x86_64-...` is deleted (now from arch.mk)
KARCH_INC  := -I$(KERNEL_DIR)/arch/$(ARCH)/include
# :22-24: drop -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel from KCFLAGS_BASE and add
#         $(KARCH_CFLAGS) $(KARCH_INC) to KCFLAGS_BASE (and $(KARCH_INC) to KASFLAGS_BASE at :49)

# after KSRC and KASM are built (:36, :45): drop every other architecture's sources
KARCH_OTHER = $(filter-out $(KERNEL_DIR)/arch/$(ARCH)/%,$(filter $(KERNEL_DIR)/arch/%,$(1)))
KSRC := $(filter-out $(call KARCH_OTHER,$(KSRC)),$(KSRC))
KASM := $(filter-out $(call KARCH_OTHER,$(KASM)),$(KASM))
```

Evidence (what I ran, not on the real tree): a scratch tree under `~/.cache/axiovarn/L14-W06/mk` with
`kernel/{core,sched,arch/x86_64,arch/aarch64}` and dummy `.c`/`.S` files, with the snippet above in a test Makefile:
* `make show` selected `arch/x86_64/a.c core/c.c sched/s.c` and `arch/x86_64/isr.S`.
* `make show ARCH=aarch64` selected `arch/aarch64/b.c core/c.c sched/s.c` and `arch/aarch64/v.S`.
* `ARCH=riscv` stopped with `No rule to make target 'kernel/arch/riscv/arch.mk'`.
* clang flag check (clang version 23.1.3) (`clang --target=aarch64-unknown-none-elf ... -c`): `-mno-sse`, `-mno-mmx`, `-mno-80387`
  and `-mcmodel=kernel` are errors for AArch64, so they cannot stay in the shared flags; `-mgeneral-regs-only
  -mno-outline-atomics` compiled an empty file with rc=0.
Not tested: an actual x86-64 kernel build with the edited `Makefile.inc` (I did not edit it, and building is L02/L06's
call), the AArch64 flags against real kernel code, and linking.

## 3. Layering check (host side, no QEMU)

A script for CI or `make test`; a draft, not added anywhere:
```sh
# fails if portable code contains asm or includes arch-private headers
rg -n '__asm__|asm volatile' kernel --glob '!kernel/arch/**' --glob '!kernel/include/ax/limine.h' && exit 1
rg -n 'include <ax/(cpu|gdt|ioapic|asm/)' kernel tests --glob '!kernel/arch/**' && exit 1
exit 0
```
Today it would fail, as it should: asm outside arch is in `core/debug_exit.c` (2), `core/main.c` (1), `core/panic.c` (2),
`include/ax/cpu.h` (12), `include/ax/sched.h` (3), `sched/sched_selftest.c` (4), `sched/switch.c` (1); `ax/cpu.h` is
included from `irq.h` and `exception.h`. These counts are from `rg -c` on main 7467771. Suggest it starts as a
non-failing report and becomes a gate once the survey's items are done.

## 4. Open points for L04 and L06 (via L14)

* L04: agree `ax_arch_` prefix; agree 1.1 (inline in an arch header or out of line); agree to move or wrap `sched_arch.c`
  and `switch.c` later (survey 8, 9); the vector-vs-logical-IRQ question (survey 5) before anyone writes `ax_trapframe`.
* L06: panic.c, main.c, printk.c/serial.h callers (survey 1, 2, 11); `bootcheck.c` externs (12) and `boot.h` additions (1.2);
  `Makefile.inc` edits (section 2), with L02.
* L05: `sched.h` inline asm, `ax_thread.rsp` layout, `sched_selftest.c` x86 code (survey 6 to 10).
