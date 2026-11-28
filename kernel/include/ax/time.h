/* ax/time.h - wall clock hook. STUB CONTRACT: declaration only.
 * Host tests implement it in tests/; L06 (via L07) binds the real clock later.
 * Filesystems call it for atime/mtime/ctime. */
#ifndef AX_TIME_H
#define AX_TIME_H
#include <stdint.h>
uint64_t ax_time_now(void);   /* seconds since 1970-01-01 00:00:00 UTC; 0 if no clock yet */
#endif
