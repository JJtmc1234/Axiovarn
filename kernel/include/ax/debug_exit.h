/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_DEBUG_EXIT_H
#define AX_DEBUG_EXIT_H

#include <ax/types.h>

/* QEMU isa-debug-exit. Writes to I/O port 0xf4, which only the QEMU isa-debug-exit
 * device handles (scripts/run-qemu.sh: iobase=0xf4,iosize=0x04, so outl). On real
 * hardware this port is undefined. Call only from test builds or when running under
 * QEMU. QEMU's exit status is (code << 1) | 1, so AX_EXIT_PASS gives 33 and
 * AX_EXIT_FAIL gives 35. */
#define AX_DEBUG_EXIT_PORT 0xf4
#define AX_EXIT_PASS 0x10
#define AX_EXIT_FAIL 0x11

#ifndef __ASSEMBLY__
/* Does not return: if the device is absent it falls into a cli/hlt loop. */
void ax_debug_exit(int code) AX_NORETURN;
#endif

#endif
