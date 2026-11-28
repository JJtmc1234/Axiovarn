<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Arch leak survey (T013, design only), revision 2

Author: L14-W06. Revision 2 re-checked against main at 7467771 (merged into agent/L14-W06), 2026-11-28.
Revision 1 (9d11f63) used main 1a86add; kernel/sched, cpu.h, irq.h and more have landed since, so all line numbers
below are new. Read-only survey: nothing under `kernel/` was modified. I built nothing; every item is from reading
the files, except where "tested" is said.

"Outside arch" means anything under `kernel/` except `kernel/arch/`, plus `tests/` callers.

## Findings

| # | Where (main 7467771) | What leaks | Proposed hook |
|---|---|---|---|
| 1 | `kernel/core/panic.c:23`, `:30` | `cli` and `hlt` inline asm in `ax_panic` | `ax_arch_irq_disable()`, `ax_arch_halt_forever()` |
| 2 | `kernel/core/main.c:14` | `hlt` loop at the end of `kmain` | `ax_arch_idle()` in a loop, or `ax_sched_idle()` once the scheduler owns it |
| 3 | `kernel/core/debug_exit.c:5,7`, `kernel/include/ax/debug_exit.h:6-15` | `outl` to I/O port 0xf4 (x86 QEMU isa-debug-exit) in core; header documents the port | `ax_arch_debug_exit(int code)` implemented in arch (x86-64: isa-debug-exit; AArch64: mechanism not decided, semihosting was withdrawn). Keep exit codes 0x10/0x11 (T004 harness depends on 33/35) |
| 4 | `kernel/include/ax/cpu.h:1-60` | Whole header is x86-64 and lives in the generic include dir: `struct ax_regs` (:19-23), `outb/inb` (:29-36), `rdmsr/wrmsr` (:38-48), `cli/sti/hlt` (:50-52), `cr2/cr3` (:54-56), `rdtsc` (:57-60) | Split. Primitives go to arch-private `kernel/arch/x86_64/include/ax/asm/x86.h`. Generic parts become the `ax_arch_*` hooks (irq, halt, cycles). `struct ax_regs` becomes opaque `struct ax_trapframe` plus accessors |
| 5 | `kernel/include/ax/irq.h:7-8,10-11,22,41`; `exception.h:5,18,22-32` | Generic API takes `struct ax_regs *` (x86 frame); `#include <ax/cpu.h>`; includes `ax/ioapic.h`; handlers keyed by x86 vector 32..255 (`AX_IRQ_VECTOR_*`); `ax_irq_eoi` and `ax_lapic_id` name the LAPIC; `exception.h:18` documents `r->rip`; `ax_exception_set_hook(unsigned vector, ...)` uses CPU vector numbers | Opaque trapframe type in these signatures; logical IRQ numbers in the portable API with vector mapping inside the x86 backend; `ax_lapic_id` -> `ax_arch_cpu_id`; `ioapic.h`, `gdt.h` marked arch-private |
| 6 | `kernel/include/ax/sched.h:134-145` | Inline asm in a generic header: `pushfq; cli; popq` (:141), `sti` guarded by flag mask `0x200` (:143), `sti; hlt; cli` (:144). Callers: `sched/sched.c:77,90,112,183,193,207,220,233,234` | `ax_arch_irq_save()` returning opaque flags, `ax_arch_irq_restore(flags)`, `ax_arch_wait_for_irq()`. Callers keep working if `ax_sched_irq_save` becomes a wrapper first |
| 7 | `kernel/include/ax/sched.h:32` | `uint64_t rsp` "MUST be first ... used by switch asm": thread struct layout is an asm contract | Embed `struct ax_arch_ctx` and pass pointers to the switch function, so no asm assumes a thread offset |
| 8 | `kernel/include/ax/sched.h:42-44,76-86` | `fs_base`, `kstack_top` ("RSP0"), `set_rsp0`/`get_fs_base` in `struct ax_sched_arch_ops` are x86 names. The hook table itself is the right pattern | Rename to `tls_base` and `kstack_top` / `set_kernel_stack`; same table shape. `sched_arch.c` already lives in arch (OK) |
| 9 | `kernel/sched/switch.c:1-30` (asm), `:36-50` (`ax_ctx_prepare`) | x86-64 `ax_ctx_switch` asm and the callee-saved register layout (rbp rbx r12-r15, `ax_thread_tramp`) are in `kernel/sched/`, not `kernel/arch/` | Move the file to `kernel/arch/x86_64/` (L04/L05 agreement). Declarations at `sched.h:129-132` get `ax_arch_` names |
| 10 | `kernel/sched/sched_selftest.c:98-106,112,124,219,225` | `rdmsr/wrmsr` of `MSR_FS_BASE`, `outb`, `cli; hlt` in a file under `kernel/sched/`. The Makefile glob compiles every `*.c` under `kernel/` (`Makefile.inc:36`) unless excluded | Move x86 pieces behind the tls/stack hooks, or move the file under arch. Check that `SCHED_SELFTEST_SRCS` is really excluded from the image (`kernel/sched/Makefile.inc:9`) |
| 11 | `kernel/core/main.c:8`, `core/printk.c:3`, `include/ax/serial.h:4`; `sched_selftest.c:210`; `tests/serial/host_test.c:6` | Early console API is `serial_*` and documented as "16550 UART on COM1 (0x3F8)" | `ax_arch_early_putc()` as the contract; `serial.h` stays as a thin portable wrapper. Share one 16550 driver between x86-64 and i686 with a port/MMIO accessor; AArch64 gets PL011 |
| 12 | `kernel/core/bootcheck.c:6,12-13,17-26,84-96` | Core includes Limine and `extern`s `limine_framebuffer_request` and `limine_firmware_type_request`, symbols defined in `arch/x86_64/boot.c`. `boot.h` already abstracts hhdm, rsdp and memmap (good), but firmware type and framebuffer are not covered | Extend `ax/boot.h`: `ax_boot_firmware()` (enum) and `ax_boot_framebuffer(struct ax_boot_fb *)`; bootcheck uses only those |
| 13 | `kernel/include/ax/boot.h:1,14-17` | `rsdp_phys` is ACPI only; no device tree pointer for AArch64; comments describe Limine revisions | Add `dtb_phys`; keep memmap API |
| 14 | `kernel/include/ax/limine.h` (whole, e.g. `:302-381` x86 ifdefs) | Vendored upstream protocol header in the generic include dir | Move to `kernel/boot/limine/` or `third_party/`, include only from Limine boot code. Do not edit the vendored content |
| 15 | `kernel/include/ax/abi_types.h:1`, `include/ax/syscall.h:109` (and the whole table) | ABI layouts and syscall numbers are the x86-64 Linux ones (`X(arch_prctl, 158)`). Fine as the x86-64 compat layer, but they sit in the generic include dir | Not urgent. When AArch64 is real, per-arch syscall number tables under the compat layer (T014 owns this); mention so nobody hardcodes numbers in core |
| 16 | `kernel/include/ax/time_now.h:3` | Comment points at `ax/time.h` "x86-64 timer API". That header no longer exists on main | Stale comment, fix with whoever owns it (L04-W14) |
| 17 | `kernel/Makefile.inc:8` | `KLINKER` hardcoded to `arch/x86_64/linker.ld` | `ARCH ?= x86_64`; `KLINKER ?= $(KERNEL_DIR)/arch/$(ARCH)/linker.ld` |
| 18 | `kernel/Makefile.inc:20` | `KTARGET` hardcoded | Set in the per-arch fragment |
| 19 | `kernel/Makefile.inc:22-24` | `-mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel` x86-only. Tested with clang `--target=aarch64-unknown-none-elf`: `-mno-sse`, `-mno-mmx`, `-mno-80387` (reported as `-mno-x87`) and `-mcmodel=kernel` are each a hard error; `-mno-red-zone` is silently accepted | Move into `KARCH_CFLAGS` in the per-arch fragment |
| 20 | `kernel/Makefile.inc:36,45` | `KSRC` and `KASM` use `find kernel ...`, which would compile every `kernel/arch/*` directory into one image | Filter other arches out. Tested in scratch (see `docs/arch-interface-draft.md` part 2) |

Already resolved since revision 1: `types.h` no longer hardcodes `usize`/`uintptr` to `u64` (now `__SIZE_TYPE__` etc., `types.h:20-22`),
so revision 1 finding #8 is closed. `printk.c:101` still says "size_t is unsigned long on x86_64" in a comment; harmless.
Also gone: `ax/time.h` (replaced by `ax/time_now.h`).

Clean (no hit) in generic code: `cpuid`, `invlpg`, `lgdt/lidt/ltr`, `0xb8000`, `swapgs`, `sysret`, `0x3f8` outside the serial.h comment.
`alloc.h`, `log.h`, `printk.h`, `string.h`, `lib/string.c` are arch neutral.

## Corrections to docs/arch-isolation-design.md section 2 (W05, e99a56c)

Checked against main 7467771. Mostly accurate. Differences:
* Row "gdt.h, ioapic.h, time.h": `ax/time.h` does not exist on main any more (deleted, replaced by `ax/time_now.h`). Drop it from the row; `time_now.h:3` has a stale comment about it (finding 16).
* Missing from the table: `sched_selftest.c` x86 asm in `kernel/sched` (finding 10), `abi_types.h`/`syscall.h` x86-64 numbering (15), `bootcheck.c` externs (12), `limine.h` placement (14).
* `exception.h` hooks are keyed by raw CPU vector (`exception.h:24`), which is the same problem as `irq.h` (finding 5), not only the frame type.
* Section 5 lists `lapic.c`, `ioapic.c`, `pic.c`, `irq.c`, `timer` files as existing x86 backend; on main only `arch_init.c arch_internal.h boot.c exception.c gdt.c gdt_encode.c idt.c idt_gate.h isr.S linker.ld sched_arch.c sched_user_selftest.c serial.c` exist (headers `irq.h`, `ioapic.h` are on main without their .c files). They are presumably on L04 branches; do not rely on them.

## Reproduce

```
rg -n '__asm__|\basm\b|\b(inb|outb|inw|outw|inl|outl)\b|\bcr[0234]\b|rdmsr|wrmsr|cpuid|rdtsc|invlpg|\b(cli|sti|hlt)\b|lgdt|lidt|0x3f8|0xb8000|\brsp\b|\brip\b|rflags' kernel --glob '!kernel/arch/**' --glob '!kernel/include/ax/limine.h'
rg -n 'include <ax/(cpu|gdt|irq|ioapic|exception|limine|serial|debug_exit)\.h>' kernel tests --glob '!kernel/arch/**'
```
