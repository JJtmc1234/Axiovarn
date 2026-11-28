/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/time_now.h - arch-neutral wall clock. Owner: L04-W14.
 * Filesystems and other portable code include THIS header, not ax/time.h
 * (which declares the x86-64 timer API). */
#ifndef AX_TIME_NOW_H
#define AX_TIME_NOW_H

#include <stdint.h>

/* Seconds since 1970-01-01 00:00:00 UTC, 0 if no clock is available yet. */
uint64_t ax_time_now(void);

#endif
