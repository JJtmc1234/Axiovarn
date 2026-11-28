/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/boot_requests.h - declarations of the Limine request objects defined in
 * kernel/arch/x86_64/boot.c (owner L06-W02). Include this from boot.c as well as
 * from readers, so the compiler rejects a type mismatch between the definition and
 * its users. Read the .response pointers; they are NULL if the bootloader did not
 * answer. Header added by L06-W13. */
#ifndef AX_BOOT_REQUESTS_H
#define AX_BOOT_REQUESTS_H

#include <ax/limine.h>

extern volatile struct limine_firmware_type_request limine_firmware_type_request;
extern volatile struct limine_framebuffer_request limine_framebuffer_request;
extern volatile struct limine_module_request limine_module_request;

#endif
