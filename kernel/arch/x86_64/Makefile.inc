# SPDX-License-Identifier: GPL-3.0-only
# kernel/arch/x86_64/Makefile.inc - x86-64 arch unit (T006). Owner: L04-W14.
#
# The kernel build is owned by kernel/Makefile.inc (L06), which globs every
# kernel/**/*.c into build/kobj/ with clang and the freestanding flags
# (-mno-red-zone -mno-sse -mcmodel=kernel). This fragment therefore defines NO
# compile rules and NO object list: a second set of rules here would build every file
# twice. It needs only -Ikernel/include, which kernel/Makefile.inc already passes, and
# L06's kernel/include/ax/{log,boot}.h.
#
# KNOWN GAP (reported to L04): kernel/Makefile.inc finds only '*.c'. isr.S (W02) must be
# assembled too; that needs '*.S' support in kernel/Makefile.inc (L06's file).
