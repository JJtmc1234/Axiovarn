// SPDX-License-Identifier: MIT
.section .text.boot
.global _start
_start:
  ldr x0, =stack_top
  mov sp, x0
  bl main
1: wfe
  b 1b
.section .bss
.balign 16
stack: .skip 4096
stack_top:
