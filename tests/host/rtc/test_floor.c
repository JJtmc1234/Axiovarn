/* SPDX-License-Identifier: MIT */
/* MOCK host test of the year window for the compiled-in AX_RTC_YEAR_FLOOR. run.sh builds it twice:
 * with the default floor and with -DAX_RTC_YEAR_FLOOR=2000. Pure decode only, no hardware. */
#include <stdio.h>
#include <ax/rtc.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    printf("MOCK floor test, AX_RTC_YEAR_FLOOR=%d\n", AX_RTC_YEAR_FLOOR);
    for (unsigned yy = 0; yy < 100; yy++) {
        unsigned y = ax_rtc_window_year((u8)yy);
        CHECK(y >= AX_RTC_YEAR_FLOOR && y <= AX_RTC_YEAR_FLOOR + 99 && y % 100 == yy, "yy=%u -> %u", yy, y);
    }
#if AX_RTC_YEAR_FLOOR == 2000
    CHECK(ax_rtc_window_year(20) == 2020, "floor 2000: yy=20 -> 2020 (got %u)", ax_rtc_window_year(20));
    CHECK(ax_rtc_window_year(0) == 2000, "floor 2000: yy=0 -> 2000");
    CHECK(ax_rtc_window_year(99) == 2099, "floor 2000: yy=99 -> 2099");
    struct ax_rtc_regs r = { 0x50, 0x59, 0x23, 0x29, 0x02, 0x20, 0x20, 0x02, AX_RTC_STATD_VRT };
    struct ax_rtc_time t;
    CHECK(ax_rtc_decode(&r, &t) == 0 && t.year == 2020, "floor 2000: decode 2020-02-29");
#elif AX_RTC_YEAR_FLOOR == 2026
    CHECK(ax_rtc_window_year(20) == 2120, "default floor: yy=20 -> 2120 (got %u)", ax_rtc_window_year(20));
    CHECK(ax_rtc_window_year(26) == 2026, "default floor: yy=26 -> 2026");
    CHECK(ax_rtc_window_year(99) == 2099, "default floor: yy=99 -> 2099");
#else
#error "unexpected floor for this test"
#endif
    printf("MOCK floor: fail=%d\n", fails);
    return fails ? 1 : 0;
}
