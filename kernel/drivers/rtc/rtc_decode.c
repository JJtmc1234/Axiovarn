/* SPDX-License-Identifier: GPL-3.0-only */
/* RTC pure functions: calendar math and register decoding. No I/O, no kernel includes beyond
 * the type header, so it builds as host code for tests. */
#include <ax/types.h>
#include <ax/rtc.h>

bool ax_rtc_is_leap(u32 y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

u8 ax_rtc_days_in_month(u32 y, u8 m)
{
    static const u8 d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12)
        return 0;
    return (m == 2 && ax_rtc_is_leap(y)) ? 29 : d[m - 1];
}

int ax_rtc_bcd_to_bin(u8 v)
{
    if ((v & 0x0F) > 9 || (v >> 4) > 9)
        return -1;
    return (v >> 4) * 10 + (v & 0x0F);
}

bool ax_rtc_time_valid(const struct ax_rtc_time *t)
{
    if (t->year < 1970 || t->year > 9999)
        return false;
    if (t->month < 1 || t->month > 12)
        return false;
    if (t->day < 1 || t->day > ax_rtc_days_in_month(t->year, t->month))
        return false;
    return t->hour < 24 && t->minute < 60 && t->second < 60;
}

u64 ax_rtc_to_unix(const struct ax_rtc_time *t)
{
    if (!ax_rtc_time_valid(t))
        return 0;
    /* days from civil (H. Hinnant), shifting the year to start in March. */
    u64 y = t->year;
    u64 m = t->month;
    if (m <= 2)
        y--;
    u64 era = y / 400;
    u64 yoe = y - era * 400;
    u64 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + t->day - 1;
    u64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    u64 days = era * 146097 + doe - 719468;  /* 719468 = days from 0000-03-01 to 1970-01-01 */
    return days * 86400 + (u64)t->hour * 3600 + (u64)t->minute * 60 + t->second;
}

/* Field decode in the clock's current format; -1 on invalid BCD. */
static int field(u8 v, bool binary)
{
    return binary ? (int)v : ax_rtc_bcd_to_bin(v);
}

/* Year window. Observed on QEMU 11.1.2 q35 (-rtc base=...,clock=vm), year register / century byte: 2069 -> 69,20; 2070 -> 70,20; 2080 -> 80,20; 2098 -> 98,19;
 * 2099 -> 99,19; 2100-01-01 -> 00,20 (not 21). A guest cannot tell which byte is right, so the century
 * byte is not used for the result; the two-digit year alone gives 2098, 2099 and 2100 here. */
u16 ax_rtc_window_year(u8 yy)
{
    u32 y = AX_RTC_YEAR_FLOOR - AX_RTC_YEAR_FLOOR % 100 + yy;
    if (y < AX_RTC_YEAR_FLOOR)
        y += 100;
    return (u16)y;
}

int ax_rtc_century_disagrees(const struct ax_rtc_regs *r, u16 year)
{
    int c = field(r->century, (r->stat_b & AX_RTC_STATB_BIN) != 0);
    return c >= 0 && c != year / 100;
}

int ax_rtc_decode(const struct ax_rtc_regs *r, struct ax_rtc_time *out)
{
    if (!(r->stat_d & AX_RTC_STATD_VRT))
        return -1;
    bool bin = (r->stat_b & AX_RTC_STATB_BIN) != 0;
    bool h24 = (r->stat_b & AX_RTC_STATB_24H) != 0;

    int sec = field(r->sec, bin);
    int min = field(r->min, bin);
    int day = field(r->day, bin);
    int mon = field(r->mon, bin);
    int yy = field(r->year, bin);
    if (sec < 0 || min < 0 || day < 0 || mon < 0 || yy < 0 || yy > 99)
        return -1;

    /* The PM flag lives in bit 7 of the hour register in 12 hour mode and must be masked
     * before BCD conversion, otherwise 0x91 would be decoded as 91. */
    bool pm = !h24 && (r->hour & 0x80);
    int hour = field(h24 ? r->hour : (u8)(r->hour & 0x7F), bin);
    if (hour < 0)
        return -1;
    if (!h24) {
        if (hour < 1 || hour > 12)
            return -1;
        if (pm)
            hour = hour == 12 ? 12 : hour + 12;
        else
            hour = hour == 12 ? 0 : hour;
    }

    struct ax_rtc_time t;
    t.year = ax_rtc_window_year((u8)yy);
    t.month = (u8)mon;
    t.day = (u8)day;
    t.hour = (u8)hour;
    t.minute = (u8)min;
    t.second = (u8)sec;
    if (!ax_rtc_time_valid(&t))
        return -1;
    *out = t;
    return 0;
}
