/* SPDX-License-Identifier: GPL-3.0-or-later */
static inline void outb(unsigned short p, unsigned char v){ __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static void puts_(const char *s){ while(*s) outb(0x3f8,*s++); }
