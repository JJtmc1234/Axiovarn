// SPDX-License-Identifier: MIT
.section .text.boot
.global _start
_start:
  ldr x0, =stack_top
  mov sp, x0
  // Enable FP/SIMD at EL1 (CPACR_EL1.FPEN = 0b11) so fp01 can run. Harmless for int tests.
  mrs x0, cpacr_el1
  orr x0, x0, #(3 << 20)
  msr cpacr_el1, x0
  isb
  bl main
1: wfe
  b 1b
.section .bss
.balign 16
stack: .skip 4096
stack_top:
