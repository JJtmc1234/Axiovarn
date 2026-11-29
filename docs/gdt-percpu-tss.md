<!-- SPDX-License-Identifier: MIT -->
# Per-CPU TSS: rsp0 and IST design note (T034, L04-W01)

Status: DESIGN ONLY, no code on main. The code exists as a prototype on `agent/L04-W01-smp-stacked3`
(5488a769, stacked on an old percpu branch, rsp0/IST1/IST2 only). Nothing here has run on an AP in QEMU.
Claims about CPU behaviour are marked "from memory" where I did not check the SDM/APM.

## 1. Rule

`ax_gdt_set_rsp0(top)` and `ax_gdt_ist_top(ist)` act on THIS CPU's TSS:

- With `AX_ARCH_ENABLE_SMP=1`: `ax_percpu_installed() ? ax_percpu()->tss : &static_bsp_tss`.
- With the flag off (default): always the static BSP TSS. Prototype check: `gdt.o` machine code identical.

`ax_percpu_installed()` is rdmsr(GS_BASE) based and never reads `%gs`, so it is safe before install.

## 2. Hazard: the fallback is wrong on an AP

Before an AP has run `ax_percpu_install`, `ax_percpu_installed()` is 0, so `ax_gdt_set_rsp0` would silently write
the BSP's TSS. Two fixes, use both:

1. Explicit target: `void ax_gdt_set_rsp0_on(struct ax_percpu *p, uint64_t top)` writes `p->tss->rsp[0]`. Code that
   runs on an AP (or on the BSP) before install, e.g. L05's planned `ax_usermode_cpu_init(self, top)`, must use it
   with `self`. `ax_gdt_set_rsp0(top)` remains for code that runs after install (scheduler switch hook).
2. Guard: in the flag-on build, the static-TSS fallback is allowed only on the BSP. Test the BSP flag of
   IA32_APIC_BASE (bit 8, from memory, unverified against the SDM); on an AP, call `ax_panic`. Never a silent write.

## 3. Who calls what

| Caller | When | Call |
|---|---|---|
| `ax_gdt_init` (BSP) | early boot | fills the static TSS: IST1 #DF, IST2 NMI, (IST3 #MC, section 5) |
| `ax_smp_start` (W14) | BSP | `ax_percpu_claim(bsp_id, ax_gdt_bsp_tss())`, `ax_percpu_install(bsp)` |
| `ax_smp_start` per AP | BSP | `ax_percpu_claim(apic, NULL)`, then `ax_gdt_ap_prepare(p)` (allocates TSS + IST stacks, sets `p->tss`) |
| `smp_ap_entry` | AP, IF=0 | `ax_gdt_ap_load(p)`, `ax_idt_load_ap()`, `ax_percpu_install(p)` (order is required: null GS wipes GS base) |
| `ax_usermode_cpu_init(self, top)` (L05, planned) | AP after install | `ax_gdt_set_rsp0_on(self, top)` |
| scheduler switch hook | every switch to a user thread | `ax_usermode_set_kstack(top)` -> `ax_gdt_set_rsp0(top)` (after install) |

`ax_usermode_set_kstack` is BSP-only today (writes the single static `percpu` in usermode.c and the static TSS). Making
it per CPU is L05's change; it needs `ax_percpu()->kstack_top` and the rule above. This note does not touch usermode.c.

## 4. Ordering constraints

1. An AP's TSS must be complete (IST slots filled) before that CPU loads the shared IDT. `ax_gdt_ap_prepare` runs on
   the BSP before the AP starts, `ax_gdt_ap_load` runs before `ax_idt_load_ap`. Already the case in smp3.
2. `p->tss` must be set before install (claim with a TSS, or prepare). `ax_gdt_ap_prepare` returns -22 if `p->tss`
   is already set.
3. Gate IST fields are indices into the CPU's own TSS, so one IDT works for all CPUs.
4. rsp0 for a CPU is set before its first ring 3 entry, never before its install.

## 5. IST3 for #MC (finding from W12, relayed by L04; I have not reproduced it)

Reported: #MC (vector 18) without an IST, taken in the SYSCALL window (after SYSCALL, before the kernel stack is
loaded), pushes its frame at the user-chosen rsp. Fix: vector 18 uses IST3.

- Size 16 KiB (`AX_IST_STACK_SIZE`), same as #DF/NMI. The #MC handler should only log and stop.
- Separate stack, not shared with #DF: a nested #MC would restart the shared stack from its top and overwrite the
  active frame.
- AP stacks come from `ax_kstack_alloc` (unmapped guard page below). The BSP's are static BSS arrays and have NO
  guard page: acceptable for now, listed as a known limit. Option: move the BSP IST stacks to `ax_kstack_alloc` once
  the kstack allocator is up (needs ordering work, not proposed here).
- Needs: `#define AX_IST_MC 3` in gdt.h, `ist = AX_IST_MC` for vector 18 in idt.c (W02), a third stack in
  `ax_gdt_init` and `ax_gdt_ap_prepare`.
- COST: this is NOT gated. It adds 16 KiB .bss and changes idt.c, so the default image changes. Needs Archie's call.
  The per-CPU rsp0/IST1/IST2 switch itself stays gated (default image unchanged).
- Handlers for #DF/NMI/#MC may run with the wrong GS (percpu.h): they must not use `%gs` before checking.

## 6. Tests

Host (no QEMU), pure code only:
- `ax_gdt_ap_prepare`: each IST slot set, distinct, 16 KiB aligned; failure leaves nothing allocated (exists today, 13 cases).
- `ax_gdt_set_rsp0_on(p, x)` writes `p->tss->rsp[0]` and nothing else. Extract the choice into a pure
  `struct ax_tss *gdt_pick_tss(int installed, int is_bsp, struct ax_percpu *cur, struct ax_tss *bsp)` so all four
  combinations are testable. `ax_percpu()` and `ax_percpu_installed()` themselves cannot run on the host (%gs, rdmsr).

QEMU `-smp N`, KVM and TCG (W14's `ax_smp_run_on` payload; `test_smp.c` already checks TR base = own TSS and DF IST):
- On each AP: `ax_gdt_set_rsp0(0xFFFFFF0000000000 + cpu*0x1000)`, read `ax_percpu()->tss->rsp[0]`, compare;
  `ax_gdt_ist_top(AX_IST_DF/NMI/MC)` equals this CPU's own TSS values; the BSP's rsp0 is unchanged afterwards.
- Negative controls: existing `AX_SMP_NEGCTL=3` (AP DF IST = BSP's) must fail; add one where the AP's `p->tss`
  is the BSP static TSS: the readback or the BSP-unchanged check must fail.
- Optional later: NMI IPI to an AP and compare its handler rsp to its own IST2 range (real use of the IST).
- Not covered by any of this: the CPU actually switching stacks on ring 3 -> 0 through the AP's rsp0 (needs an AP
  running user code, L05 work).

## 6a. Known limits

- The BSP's IST stacks (#DF, NMI, and IST3 if approved) are static BSS arrays with NO guard page. An overflow runs
  into the neighbouring BSS object. AP IST stacks have a guard page (`ax_kstack_alloc`).
- The BSP-only fallback guard uses IA32_APIC_BASE bit 8. In the code it is marked "FROM MEMORY, UNVERIFIED AGAINST
  THE SDM", and it is proven in QEMU, not assumed: via `ax_smp_run_on`, the BSP must read 1 and every AP 0.
- No SMP TLB or other per-CPU state is touched here.

## 7. Decisions (status)

1. APPROVED by L04: `ax_gdt_set_rsp0_on` plus the BSP-only fallback guard (section 2), with `gdt_pick_tss` host-tested for all four combinations.
2. OPEN, with Archie via L04: the IST3/#MC change as an ungated default-image change (section 5); W02 owns the idt.c line. Do not code it until answered.
3. OPEN: L05 to confirm `ax_usermode_cpu_init(self, top)` will use `ax_gdt_set_rsp0_on(self, top)`.
4. Implementation goes into a new branch on main after smp-m lands, on L04's word.
