/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
__attribute__((section(".mb2"),used,aligned(8)))
static const unsigned int hdr[] = { 0xe85250d6, 0, 24, (unsigned)-(0xe85250d6u+0u+24u), 0, 8 };
__attribute__((noreturn,used)) void kmain(unsigned magic){
  puts_("MB2-REACHED magic="); 
  for(int i=28;i>=0;i-=4){ outb(0x3f8,"0123456789abcdef"[(magic>>i)&15]); }
  puts_("\r\n"); for(;;) __asm__ volatile("cli;hlt");
}
__asm__(".section .text\n.global _start\n_start:\n cli\n movl $stk_top,%esp\n pushl %ebx\n pushl %eax\n call kmain\n1: hlt\n jmp 1b\n.section .bss\n.align 16\nstk: .skip 8192\nstk_top:\n");
