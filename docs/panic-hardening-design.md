<!-- SPDX-License-Identifier: MIT -->
# Design: hardened panic / exception output (design only, nothing implemented)

Worker L04-W03, 2026-11-28, base main a8ba67e1. Ruling from L04: default stays today's raw dump; a config switch selects the hardened form.
Owner of the code: `kernel/arch/x86_64/exception.c` (mine, T006) and `kernel/core/panic.c` (L06). printk `%p` policy is L06's and is NOT part of this note.

## Switch
`AX_PANIC_HARDENED` (Kconfig bool `PANIC_HARDENED`, default n, passed as `-DAX_PANIC_HARDENED=1`). n = today's output byte for byte. y = the forms below.
`AX_BOOT_TEST` builds keep raw output regardless (tests and the harness read it): `#if defined(AX_PANIC_HARDENED) && !defined(AX_BOOT_TEST)`.

## Lines affected (exception.c on main a8ba67e1; line numbers as of that tree, re-check before coding)
| Output | Today | Hardened |
|---|---|---|
| `ax_panic("unrecoverable CPU exception %u (%s) at rip=%p")` (:259) and the #PF / other variants (:299, :311) | raw rip | `kimg+0xOFF` if rip is inside `[__kernel_start, __kernel_end)`, else `<other>` (user rip: `user` only) |
| `#BP at rip=0x...` (:287) | raw | same form |
| `reg_line` RAX..R15, RBP, RSP (:160-163) | raw hex | value masked to `<kaddr>` when it is in the kernel half (>= 0xffff800000000000) and is not a code address; code addresses in the image print as `kimg+0xOFF`; user-half values and small integers stay raw (needed to debug) |
| RIP/RFL/CS/SS (:166) | raw | RIP as above, flags/selectors raw |
| CR0, CR4 | raw | raw (no addresses) |
| CR2 (:164, `dump_pf` page fault line) | raw | same masking rule as GPRs (user-half faulting address stays: it is the diagnosis) |
| CR3 | raw physical | `<phys>` (it is a physical address of the page-table root) |
| `dump_stack` (:209-221): address column + 8 raw words | raw | address column dropped (`sp+0x00..0x38`), words follow the GPR rule |
| `ax_panic` message text itself | goes to serial and klog | unchanged; callers must not print addresses (heap_bug prints `%p`: change to the same `kimg+` helper or drop it; that file is W07/L04, noted not touched) |
| `ax_dump_regs` called from other code (watchdog, tests) | raw | follows the same switch |

Helper to add (private to exception.c): `static void put_addr(uint64_t v)` implementing the table, and `static int in_kimage(uint64_t)` using the linker symbols
`__kernel_start` / `__kernel_end` (they exist in linker.ld; if not, `__text_start` .. `__bss_end`; verify before coding). No allocation, no printk, same reentrancy rules as the current panic path.

## Trade-off to decide (CEO/L04, not me)
Raw values are what make a crash report debuggable by anyone without the machine. Hardened keeps code offsets (enough with `kernel.elf` to find the function) and loses
data pointers and stack addresses. If KASLR is not on, the raw dump hides nothing an attacker does not already know from the image, so the switch matters only
once the slide or HHDM randomisation exists (L16 KASLR phase). Suggest: ship the switch, keep default raw until KASLR lands, flip the default together with it.

## Tests (to write when approved)
1. Host (pure): `put_addr` against a table of values (kernel code, kernel data, user, small, boundary 0xffff7fff.../0xffff8000..., image start/end-1/end).
2. QEMU: existing exception tests (`arch_x86_64_exceptions`, `arch_x86_64_pf`) unchanged under default; one new in-guest case builds with `-DAX_PANIC_HARDENED=1` (without AX_BOOT_TEST) and checks the
   serial log of a deliberate kernel #BP/#PF panic contains `kimg+0x` and NO `0xffffffff8`/`0xffff8` literal (negative control: the same build with the switch off must fail the check).
3. Run the usual matrix (boot suite, full flags, usermode scripts) with the switch OFF to prove byte-identical default output (`diff` of the default-boot log, plus a diff of the panic text from a deliberate fault).
Risk: a panic test that greps for `rip=0x` in a default build would break only if the switch is on; I found none (unverified: not every suite was grepped).
