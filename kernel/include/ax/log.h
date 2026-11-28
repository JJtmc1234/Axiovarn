/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/log.h - kernel logging and panic hooks. STUB CONTRACT: declarations only.
 * Host tests implement these in tests/; L06 binds the real ones later. */
#ifndef AX_LOG_H
#define AX_LOG_H
enum { AX_LOG_ERR = 0, AX_LOG_WARN = 1, AX_LOG_INFO = 2, AX_LOG_DEBUG = 3 };
/* printf-style subset the implementation must support: %s %d %u %x %lu %lx %llu %llx %c %%. */
void ax_log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void ax_panic(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
#endif
