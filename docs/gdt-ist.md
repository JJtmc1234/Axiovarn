<!-- SPDX-License-Identifier: MIT -->
# IST stacks (GDT/TSS, L04-W01)

| IST | Vector | Name | Where it is set |
|---|---|---|---|
| 1 (`AX_IST_DF`) | 8 | #DF double fault | `ax_gdt_ist_for_vector`, used by `ax_idt_init` |
| 2 (`AX_IST_NMI`) | 2 | NMI | same |
| 3 (`AX_IST_MC`) | 18 | #MC machine check | same |

`ax_gdt_ist_for_vector(v)` (gdt.h) is the single table; every other vector gets 0 (no stack switch). Pure inline, so host tests cover all 256 vectors.

Why #MC has its own stack: W12 reported that #MC without an IST, taken in the SYSCALL window (after SYSCALL, before the kernel stack is loaded), pushes its frame at the user-chosen rsp. That is W12's finding, relayed; I did not reproduce it, and no #MC was injected here.
Separate from #DF and NMI so a nested exception does not restart a shared stack at its top.

Size and alignment: each stack is `AX_IST_STACK_SIZE` (16 KiB), 16-byte aligned, TSS slot = stack base + size (aligned top).
- BSP: three static BSS arrays (`ist_stack_df/nmi/mc`). Default image: .bss grows by exactly 16384 bytes.
- APs (`AX_ARCH_ENABLE_SMP=1`): `ax_gdt_ap_prepare` allocates three separate `ax_kstack_alloc(4)` stacks per CPU, never the BSP's.

KNOWN LIMIT: the BSP IST stacks are static BSS with NO guard page, so an overflow runs into the neighbouring BSS object. AP stacks have a guard page. Moving the BSP stacks to `ax_kstack_alloc` is a follow-up.

Handlers for NMI/#DF/#MC may run with the wrong GS (see percpu.h): they must not use `%gs`.

Evidence (see the branch report): host `tests/host/idt/w01_idt_ist_selfcheck.c`, `tests/host/gdt/w01_gdt_ap_selfcheck.c`; QEMU suite `arch_x86_64_ist` (`kernel/arch/x86_64/test_ist.c`) reads the live IDT (sidt) and live TSS (sgdt+str). It reads only: no #MC injection.
