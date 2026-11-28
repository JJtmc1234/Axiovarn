// SPDX-License-Identifier: MIT
// Entry for the static Linux user-mode flavour (-DTR_USER), run under qemu-aarch64.
.section .text
.global _start
_start:
  mov x29, #0
  bl main
  mov x0, #0
  mov x8, #94        // exit_group
  svc #0
