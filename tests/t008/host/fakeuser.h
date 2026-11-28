/* SPDX-License-Identifier: MIT */
/* Fake user address space for host tests: one mapped window; everything else inside the user range is
 * "valid but unmapped" (the copy primitive returns -AX_EFAULT, like a fixup after a page fault).
 * Copies go byte by byte so a straddling copy writes up to the fault (as hardware would). */
#ifndef T008_FAKEUSER_H
#define T008_FAKEUSER_H
#include <stdint.h>
#ifdef AX_QEMU
#include <ax/string.h>
#else
#include <string.h>
#endif
#include <ax/syscall_dispatch.h>

#define UBASE 0x10000000ULL
#define USIZE 0x10000ULL
static uint8_t um[USIZE];
static long to_user_calls, from_user_calls;
static int mapped(uint64_t a) { return a >= UBASE && a < UBASE + USIZE; }
static int fu_copy_from(void *k, uint64_t u, size_t n)
{ from_user_calls++; for (size_t i = 0; i < n; i++) { if (!mapped(u + i)) return -AX_EFAULT; ((uint8_t *)k)[i] = um[u + i - UBASE]; } return 0; }
static int fu_copy_to(uint64_t u, const void *k, size_t n)
{ to_user_calls++; for (size_t i = 0; i < n; i++) { if (!mapped(u + i)) return -AX_EFAULT; um[u + i - UBASE] = ((const uint8_t *)k)[i]; } return 0; }
#endif
