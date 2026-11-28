/* ax/bootcheck.h - boot-time sanity checks (L06-W13). Called once from kmain. */
#ifndef AX_BOOTCHECK_H
#define AX_BOOTCHECK_H

/* Logs what the bootloader handed us. Non-allocating, safe with no console
 * other than serial. Currently: Limine framebuffer geometry. */
void bootcheck_run(void);

#endif
