/* SPDX-License-Identifier: GPL-3.0-or-later */
#define LIMINE_NO_POINTERS
#include <stdint.h>
#include "limine.h"
#include "common.h"
__attribute__((used,section(".limine_requests"))) static volatile uint64_t base_rev[3] = LIMINE_BASE_REVISION(3);
__attribute__((used,section(".limine_requests"))) static volatile struct limine_firmware_type_request fw = { .id = LIMINE_FIRMWARE_TYPE_REQUEST_ID, .revision = 0 };
__attribute__((noreturn,used)) void kmain(void){
  puts_("LIMINE32-REACHED\r\n"); for(;;) __asm__ volatile("cli;hlt");
}
__asm__(".section .text\n.global _start\n_start:\n cli\n movl $stk_top,%esp\n call kmain\n1: hlt\n jmp 1b\n.section .bss\n.align 16\nstk: .skip 8192\nstk_top:\n");
