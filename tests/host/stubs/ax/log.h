/* SPDX-License-Identifier: MIT */
/* HOST TEST STUB for ax/log.h (L06/L07 not landed). Used via -idirafter only. */
#ifndef AX_HOST_STUB_LOG_H
#define AX_HOST_STUB_LOG_H
void ax_panic(const char *fmt, ...) __attribute__((noreturn));
#define ax_log(level, ...) ((void)0)
#endif
