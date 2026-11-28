/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/bootcheck.h - boot-time sanity checks (L06-W13). Called once from kmain. */
#ifndef AX_BOOTCHECK_H
#define AX_BOOTCHECK_H

/* Logs what the bootloader handed us. Non-allocating, safe with no console
 * other than serial. Currently: Limine framebuffer geometry. */
void bootcheck_run(void);

/* End of kmain. With -DAX_BOOT_TEST=1 it exits QEMU via isa-debug-exit (33 pass,
 * 35 fail). Without it, it does nothing and kmain idles as before. */
void bootcheck_finish(void);

#endif
