/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_RTC_H
#define AX_RTC_H

/* CMOS real-time clock (T024). Reads the MC146818-compatible RTC through ports 0x70/0x71 and
 * returns UTC seconds since 1970. The RTC is assumed to hold UTC. ax_time_now() is bound to
 * ax_rtc_read_unix() by L04 (ax/time_now.h); this header does not declare ax_time_now. */

#include <ax/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AX_RTC_REG_SEC       0x00u
#define AX_RTC_REG_MIN       0x02u
#define AX_RTC_REG_HOUR      0x04u
#define AX_RTC_REG_DAY       0x07u
#define AX_RTC_REG_MON       0x08u
#define AX_RTC_REG_YEAR      0x09u
#define AX_RTC_REG_STATA     0x0Au
#define AX_RTC_REG_STATB     0x0Bu
#define AX_RTC_REG_STATD     0x0Du
#define AX_RTC_REG_CENTURY   0x32u  /* only a hint: not present or not BCD on some machines */

#define AX_RTC_STATA_UIP     0x80u  /* update in progress */
#define AX_RTC_STATB_24H     0x02u  /* 1 = 24 hour mode */
#define AX_RTC_STATB_BIN     0x04u  /* 1 = binary, 0 = BCD */
#define AX_RTC_STATD_VRT     0x80u  /* 1 = RAM and time valid (battery ok) */

/* Bounds so no loop can spin forever on a broken clock. */
/* Year window (T024). The RTC year register holds only two digits, and the century byte is not
 * trustworthy (real QEMU run: -rtc base=2099-12-31T23:59:50 gives year=99 century=19). So the
 * decoded year is the unique year in [AX_RTC_YEAR_FLOOR, AX_RTC_YEAR_FLOOR + 99] whose last two
 * digits match the year register. The century byte is only cross-checked, never used for the result.
 *
 * A clock set to a year BEFORE the floor reads exactly 100 years late (floor 2026: 2020 reads as
 * 2120, yy=25 reads as 2125). That is deliberate and not detectable from the registers.
 * Override with -DAX_RTC_YEAR_FLOOR=<year> (2000..2200); the default must not be later than the real
 * date at build time, so bump it when releasing. rtc.h is the only header callers need. */
#ifndef AX_RTC_YEAR_FLOOR
#define AX_RTC_YEAR_FLOOR    2026
#endif
_Static_assert(AX_RTC_YEAR_FLOOR >= 2000 && AX_RTC_YEAR_FLOOR <= 2200,
               "AX_RTC_YEAR_FLOOR must be in 2000..2200");

#define AX_RTC_UIP_POLLS     4000   /* register reads while waiting for UIP to clear */
#define AX_RTC_READ_TRIES    5      /* snapshot pairs before giving up */

struct ax_rtc_time {
    u16 year;  /* full year, e.g. 2026 */
    u8 month, day, hour, minute, second;  /* month 1..12, day 1..31, hour 0..23 */
};

/* Raw register snapshot exactly as read from CMOS (no decoding). */
struct ax_rtc_regs {
    u8 sec, min, hour, day, mon, year, century;
    u8 stat_b, stat_d;
};

/* ---- Pure functions (kernel/drivers/rtc/rtc_decode.c), no port I/O ---- */
bool ax_rtc_is_leap(u32 year);
/* Days in month 1..12 of year; 0 for an invalid month. */
u8 ax_rtc_days_in_month(u32 year, u8 month);
/* BCD byte to 0..99, or -1 if either nibble is above 9. */
int ax_rtc_bcd_to_bin(u8 v);
/* true if t is a real calendar time with year 1970..9999. */
bool ax_rtc_time_valid(const struct ax_rtc_time *t);
/* Seconds since 1970-01-01 00:00:00 UTC; 0 if t is not valid (use ax_rtc_time_valid to tell). */
u64 ax_rtc_to_unix(const struct ax_rtc_time *t);
/* Year from the two-digit register using the window above: unique year in
 * [AX_RTC_YEAR_FLOOR, AX_RTC_YEAR_FLOOR + 99] with last two digits yy (0..99). */
u16 ax_rtc_window_year(u8 yy);
/* Decode a raw snapshot using the formats in r->stat_b (BCD/binary, 12/24 hour, PM bit in
 * hour bit 7). The year comes from ax_rtc_window_year; r->century is ignored for the result.
 * Returns 0, or -1 if any field is invalid or the clock is not valid (stat_d VRT clear). */
int ax_rtc_decode(const struct ax_rtc_regs *r, struct ax_rtc_time *out);
/* 1 if the century byte decodes (in the snapshot's format) and disagrees with year/100,
 * else 0 (agrees, or the byte is not a valid number). For a one-line log only. */
int ax_rtc_century_disagrees(const struct ax_rtc_regs *r, u16 year);

/* ---- CMOS access (kernel/drivers/rtc/rtc.c) ---- */
/* read returns CMOS register idx (0..0x7F). The default backend writes idx to port 0x70 with
 * bit 7 clear (so NMI is left enabled) and reads port 0x71. Not locked: single caller. */
struct ax_rtc_ops {
    u8 (*read)(void *ctx, u8 idx);
    void *ctx;
};
/* NULL restores the default port backend (not available when built with AX_RTC_HOST). */
void ax_rtc_set_ops(const struct ax_rtc_ops *ops);
/* Consistent read: wait for UIP clear, snapshot, wait again, snapshot, accept only if equal;
 * bounded retries. 0 ok, -1 unstable, stuck UIP, VRT clear or invalid time. */
int ax_rtc_read(struct ax_rtc_time *out);
/* Seconds since 1970 UTC, 0 if the clock cannot be read. */
u64 ax_rtc_read_unix(void);

#ifdef __cplusplus
}
#endif

#endif
