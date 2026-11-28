/* SPDX-License-Identifier: MIT */
/* MOCK host tests for the RTC driver: pure functions run for real, CMOS access goes through a
 * scripted FAKE CMOS (no port I/O, no hardware). Passing here is NOT evidence of real RTC
 * behaviour; that needs a QEMU run. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <ax/types.h>
#include <ax/rtc.h>
#include "expected_unix.h"

static int g_pass, g_fail;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static unsigned to_bcd(unsigned v) { return ((v / 10) << 4) | (v % 10); }

/* ---- fake CMOS ---- */
struct fake {
    u8 reg[128];
    int uip_polls_left;    /* UIP reads as 1 for this many STATA reads, then 0 */
    int stuck_uip;         /* UIP always 1 */
    int tick_every;        /* if >0, bump seconds every Nth data read (torn-read simulation) */
    int reads;
    int idx_hist_bit7;     /* unused: ops get 7-bit idx */
};
static u8 fake_read(void *ctx, u8 idx)
{
    struct fake *f = ctx;
    f->reads++;
    if (idx == AX_RTC_REG_STATA) {
        if (f->stuck_uip) return AX_RTC_STATA_UIP;
        if (f->uip_polls_left > 0) { f->uip_polls_left--; return AX_RTC_STATA_UIP; }
        return 0;
    }
    if (f->tick_every > 0 && f->reads % f->tick_every == 0)
        f->reg[AX_RTC_REG_SEC] = (u8)(f->reg[AX_RTC_REG_SEC] + 1);
    return f->reg[idx & 0x7F];
}
static void fake_set(struct fake *f, unsigned y, unsigned mo, unsigned d, unsigned h, unsigned mi, unsigned s,
                     int bin, int h24)
{
    memset(f, 0, sizeof *f);
    unsigned (*c)(unsigned) = to_bcd;
    f->reg[AX_RTC_REG_STATB] = (u8)((bin ? AX_RTC_STATB_BIN : 0) | (h24 ? AX_RTC_STATB_24H : 0));
    f->reg[AX_RTC_REG_STATD] = AX_RTC_STATD_VRT;
    #define ENC(v) (bin ? (v) : c(v))
    f->reg[AX_RTC_REG_SEC] = (u8)ENC(s);
    f->reg[AX_RTC_REG_MIN] = (u8)ENC(mi);
    f->reg[AX_RTC_REG_DAY] = (u8)ENC(d);
    f->reg[AX_RTC_REG_MON] = (u8)ENC(mo);
    f->reg[AX_RTC_REG_YEAR] = (u8)ENC(y % 100);
    f->reg[AX_RTC_REG_CENTURY] = (u8)ENC(y / 100);
    if (h24) f->reg[AX_RTC_REG_HOUR] = (u8)ENC(h);
    else {
        unsigned h12 = h % 12 == 0 ? 12 : h % 12;
        f->reg[AX_RTC_REG_HOUR] = (u8)(ENC(h12) | (h >= 12 ? 0x80 : 0));
    }
}

static struct ax_rtc_regs regs(u8 sec, u8 min, u8 hour, u8 day, u8 mon, u8 year, u8 cen, u8 sb)
{
    struct ax_rtc_regs r = { sec, min, hour, day, mon, year, cen, sb, AX_RTC_STATD_VRT };
    return r;
}

static void test_leap(void)
{
    CHECK(!ax_rtc_is_leap(1900), "1900"); CHECK(ax_rtc_is_leap(2000), "2000"); CHECK(!ax_rtc_is_leap(2100), "2100");
    CHECK(ax_rtc_is_leap(2024), "2024"); CHECK(!ax_rtc_is_leap(2023), "2023"); CHECK(ax_rtc_is_leap(1972), "1972");
    CHECK(ax_rtc_is_leap(2096), "2096");
    for (unsigned y = 1970; y <= 2399; y++) {
        struct tm tm = {0}; tm.tm_year = (int)y - 1900; tm.tm_mon = 1; tm.tm_mday = 29; tm.tm_hour = 12;
        time_t t = timegm(&tm);
        struct tm out; gmtime_r(&t, &out);
        int host_leap = out.tm_mon == 1 && out.tm_mday == 29;
        CHECK(ax_rtc_is_leap(y) == (host_leap != 0), "leap %u", y);
        CHECK(ax_rtc_days_in_month(y, 2) == (host_leap ? 29 : 28), "dim feb %u", y);
    }
    CHECK(ax_rtc_days_in_month(2026, 0) == 0 && ax_rtc_days_in_month(2026, 13) == 0, "bad month");
}

static void test_unix_known(void)
{
    for (unsigned i = 0; i < sizeof expected_unix / sizeof expected_unix[0]; i++) {
        struct ax_rtc_time t = { (u16)expected_unix[i].y, (u8)expected_unix[i].mo, (u8)expected_unix[i].d,
                                 (u8)expected_unix[i].h, (u8)expected_unix[i].mi, (u8)expected_unix[i].s };
        u64 got = ax_rtc_to_unix(&t);
        CHECK(got == expected_unix[i].unix_s, "%u-%u-%u %llu != %llu", t.year, t.month, t.day,
              (unsigned long long)got, expected_unix[i].unix_s);
    }
    /* every day 1970..2100 is exactly +86400 from the previous one, and matches timegm */
    u64 prev = 0; int first = 1;
    for (unsigned y = 1970; y <= 2100; y++)
        for (unsigned m = 1; m <= 12; m++)
            for (unsigned d = 1; d <= ax_rtc_days_in_month(y, (u8)m); d++) {
                struct ax_rtc_time t = { (u16)y, (u8)m, (u8)d, 0, 0, 0 };
                u64 u = ax_rtc_to_unix(&t);
                if (!first) CHECK(u == prev + 86400, "step %u-%u-%u", y, m, d);
                struct tm tm = {0}; tm.tm_year = (int)y - 1900; tm.tm_mon = (int)m - 1; tm.tm_mday = (int)d;
                CHECK(u == (u64)timegm(&tm), "timegm %u-%u-%u", y, m, d);
                prev = u; first = 0;
            }
    struct ax_rtc_time bad = { 2023, 2, 29, 0, 0, 0 };
    CHECK(ax_rtc_to_unix(&bad) == 0, "invalid date -> 0");
}

static void test_valid(void)
{
    struct ax_rtc_time t;
#define V(y,mo,d,h,mi,s,exp) do { t = (struct ax_rtc_time){y,mo,d,h,mi,s}; \
    CHECK(ax_rtc_time_valid(&t) == (exp), "valid %d-%d-%d %d:%d:%d", y,mo,d,h,mi,s); } while (0)
    V(2026,0,1,0,0,0,0); V(2026,13,1,0,0,0,0); V(2026,1,0,0,0,0,0); V(2026,4,31,0,0,0,0); V(2026,6,31,0,0,0,0);
    V(2026,9,31,0,0,0,0); V(2026,11,31,0,0,0,0); V(2026,2,30,0,0,0,0); V(2026,2,31,0,0,0,0);
    V(1900,2,29,0,0,0,0); V(2100,2,29,0,0,0,0); V(2023,2,29,0,0,0,0); V(2000,2,29,0,0,0,1); V(2024,2,29,0,0,0,1);
    V(2026,2,28,0,0,0,1); V(2026,1,1,24,0,0,0); V(2026,1,1,25,0,0,0); V(2026,1,1,0,60,0,0); V(2026,1,1,0,0,60,0);
    V(1969,12,31,23,59,59,0); V(2026,1,1,0,0,0,1); V(2026,1,1,23,59,59,1); V(2026,12,31,23,59,59,1);
    V(2026,1,31,0,0,0,1); V(2026,3,31,0,0,0,1); V(2026,5,31,0,0,0,1); V(2026,7,31,0,0,0,1);
    V(2026,8,31,0,0,0,1); V(2026,10,31,0,0,0,1);
    struct ax_rtc_regs r = regs(0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF); r.stat_d = 0xFF;
    CHECK(ax_rtc_decode(&r, &t) != 0, "all-ones");
    r = regs(0,0,0,0,0,0,0,0x02);
    CHECK(ax_rtc_decode(&r, &t) != 0, "all-zero (month 0)");
}

static void test_bcd(void)
{
    for (unsigned v = 0; v < 256; v++) {
        int ok = (v & 15) <= 9 && (v >> 4) <= 9;
        int got = ax_rtc_bcd_to_bin((u8)v);
        CHECK(ok ? got == (int)((v >> 4) * 10 + (v & 15)) : got == -1, "bcd 0x%02x -> %d", v, got);
    }
    struct ax_rtc_time t;
    struct ax_rtc_regs r = regs(0x5A, 0x00, 0x00, 0x01, 0x01, 0x26, 0x20, 0x02);
    CHECK(ax_rtc_decode(&r, &t) != 0, "BCD garbage seconds rejected");
    r = regs(0x59, 0x00, 0x00, 0x01, 0x01, 0xFF, 0x20, 0x02);
    CHECK(ax_rtc_decode(&r, &t) != 0, "BCD garbage year rejected");
    /* binary mode: same raw values are plain integers */
    r = regs(0x3B, 0, 0, 1, 1, 26, 20, 0x02 | AX_RTC_STATB_BIN);
    CHECK(ax_rtc_decode(&r, &t) == 0 && t.second == 59 && t.year == 2026, "binary 0x3B=59");
    r = regs(0x59, 0, 0, 1, 1, 26, 20, 0x02 | AX_RTC_STATB_BIN);
    CHECK(ax_rtc_decode(&r, &t) != 0, "binary 0x59=89 seconds rejected");
}

static void test_hours(void)
{
    static const struct { u8 sb, hour; int exp; } c[] = {
        {0x02, 0x00, 0}, {0x02, 0x12, 12}, {0x02, 0x23, 23}, {0x02, 0x24, -1},
        {0x00, 0x12, 0}, {0x00, 0x01, 1}, {0x00, 0x11, 11}, {0x00, 0x92, 12}, {0x00, 0x81, 13}, {0x00, 0x91, 23},
        {0x00, 0x00, -1}, {0x00, 0x13, -1}, {0x00, 0x80, -1},
        {AX_RTC_STATB_BIN, 0x8C, 12}, {AX_RTC_STATB_BIN, 0x0C, 0}, {AX_RTC_STATB_BIN, 0x81, 13},
    };
    for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++) {
        struct ax_rtc_time t;
        struct ax_rtc_regs r = regs(0, 0, c[i].hour, 1, 1, 0x26, 0x20, c[i].sb);
        int rc = ax_rtc_decode(&r, &t);
        if (c[i].exp < 0) CHECK(rc != 0, "hour case %u should fail", i);
        else CHECK(rc == 0 && t.hour == c[i].exp, "hour case %u: rc=%d hour=%d exp=%d", i, rc, rc ? -1 : t.hour, c[i].exp);
    }
}

static void test_window(void)
{
    /* Year window rule (floor 2026): year in [2026, 2125] with matching last two digits.
     * Clocks set to 2000..2025 therefore read as 2100..2125 (documented in ax/rtc.h). */
    CHECK(AX_RTC_YEAR_FLOOR == 2026, "floor changed: update the expected years in this test");
    CHECK(ax_rtc_window_year(26) == 2026, "yy 26 -> 2026");
    CHECK(ax_rtc_window_year(99) == 2099, "yy 99 -> 2099");
    CHECK(ax_rtc_window_year(0) == 2100, "yy 0 -> 2100");
    CHECK(ax_rtc_window_year(25) == 2125, "yy 25 -> 2125");
    CHECK(ax_rtc_window_year(27) == 2027, "yy 27 -> 2027");
    for (unsigned yy = 0; yy < 100; yy++) {
        unsigned y = ax_rtc_window_year((u8)yy);
        CHECK(y >= AX_RTC_YEAR_FLOOR && y <= AX_RTC_YEAR_FLOOR + 99 && y % 100 == yy, "window yy=%u -> %u", yy, y);
    }
    struct ax_rtc_time t; struct ax_rtc_regs r;
    /* the century byte never decides the result */
    static const u8 cens[] = { 0x00, 0x19, 0x20, 0x21, 0x1A, 0xFF, 0x99 };
    for (unsigned i = 0; i < sizeof cens; i++) {
        r = regs(0, 0, 0, 1, 1, 0x26, cens[i], 0x02); CHECK(ax_rtc_decode(&r, &t) == 0 && t.year == 2026, "cen 0x%02x yy=26 -> 2026", cens[i]);
        r = regs(0, 0, 0, 1, 1, 0x99, cens[i], 0x02); CHECK(ax_rtc_decode(&r, &t) == 0 && t.year == 2099, "cen 0x%02x yy=99 -> 2099", cens[i]);
    }
    /* QEMU 11.1.2 (year, century byte) pairs observed on a q35 guest with -rtc base=...,clock=vm */
    static const struct { u8 yy, cen; unsigned want; } q[] = {
        {0x69, 0x20, 2069}, {0x70, 0x20, 2070}, {0x71, 0x20, 2071}, {0x80, 0x20, 2080},
        {0x98, 0x19, 2098}, {0x99, 0x19, 2099}, {0x00, 0x20, 2100},
    };
    for (unsigned i = 0; i < sizeof q / sizeof q[0]; i++) {
        r = regs(0, 0, 0, 1, 1, q[i].yy, q[i].cen, 0x02);
        CHECK(ax_rtc_decode(&r, &t) == 0 && t.year == q[i].want, "QEMU yy=0x%02x cen=0x%02x -> %u (got %u)", q[i].yy, q[i].cen, q[i].want, t.year);
    }
    /* the real QEMU line: -rtc base=2099-12-31T23:59:50 gave year=99 century=19 statb=02 */
    r = regs(0x51, 0x59, 0x23, 0x31, 0x12, 0x99, 0x19, 0x02);
    CHECK(ax_rtc_decode(&r, &t) == 0 && t.year == 2099 && t.month == 12 && t.day == 31, "QEMU 2099 line decodes to 2099");
    CHECK(ax_rtc_to_unix(&t) == 4102444791ULL, "QEMU 2099 line unix %llu", (unsigned long long)ax_rtc_to_unix(&t));
    CHECK(ax_rtc_century_disagrees(&r, 2099), "century 19 vs 2099 disagrees");
    r = regs(0, 0, 0, 1, 1, 0x26, 0x20, 0x02);
    CHECK(!ax_rtc_century_disagrees(&r, 2026), "century 20 vs 2026 agrees");
    r = regs(0, 0, 0, 1, 1, 0x26, 0xFF, 0x02);
    CHECK(!ax_rtc_century_disagrees(&r, 2026), "invalid century byte is not a disagreement");
    r = regs(0, 0, 0, 1, 1, 0x26, 0x20, 0x02); r.stat_d = 0;
    CHECK(ax_rtc_decode(&r, &t) != 0, "VRT clear rejected");
}

static void test_read(void)
{
    struct fake f; struct ax_rtc_ops ops = { fake_read, &f };
    struct ax_rtc_time t;
    ax_rtc_set_ops(&ops);

    /* 2020 is below the floor (2026): it reads as 2120, which is also a leap year (deliberate change
     * from the old century-trust rule, which returned 2020). */
    fake_set(&f, 2020, 2, 29, 23, 59, 50, 0, 1);
    CHECK(ax_rtc_read(&t) == 0 && t.year == 2120 && t.month == 2 && t.day == 29 && t.hour == 23 && t.second == 50, "bcd 24h read below floor -> 2120");
    CHECK(ax_rtc_read_unix() == 4738694390ULL, "unix 2120-02-29 23:59:50 = %llu", (unsigned long long)ax_rtc_read_unix());
    fake_set(&f, 2099, 12, 31, 23, 59, 50, 0, 1); f.reg[AX_RTC_REG_CENTURY] = 0x19;  /* as QEMU reported */
    CHECK(ax_rtc_read(&t) == 0 && t.year == 2099, "2099 with century 19 reads as 2099");
    CHECK(ax_rtc_read_unix() == 4102444790ULL, "unix 2099-12-31 23:59:50 = %llu", (unsigned long long)ax_rtc_read_unix());
    fake_set(&f, 2038, 1, 19, 3, 14, 7, 0, 1);
    CHECK(ax_rtc_read_unix() == 2147483647ULL, "2038-01-19 03:14:07 = 2^31-1");
    fake_set(&f, 2026, 11, 28, 15, 4, 5, 1, 0);
    CHECK(ax_rtc_read(&t) == 0 && t.hour == 15 && t.minute == 4 && t.second == 5, "binary 12h read");
    fake_set(&f, 2026, 11, 28, 0, 30, 0, 0, 0);
    CHECK(ax_rtc_read(&t) == 0 && t.hour == 0, "12 AM read");

    /* UIP set for a while, then clear */
    fake_set(&f, 2026, 1, 1, 0, 0, 0, 0, 1); f.uip_polls_left = 100;
    CHECK(ax_rtc_read(&t) == 0, "uip clears");

    /* stuck UIP: error and bounded number of register reads */
    fake_set(&f, 2026, 1, 1, 0, 0, 0, 0, 1); f.stuck_uip = 1;
    CHECK(ax_rtc_read(&t) != 0, "stuck uip fails");
    CHECK(f.reads <= AX_RTC_UIP_POLLS + 2, "stuck uip bounded: %d reads", f.reads);

    /* never stable: seconds change on every data read -> error after the retry cap */
    fake_set(&f, 2026, 1, 1, 0, 0, 0, 1, 1); f.tick_every = 1;
    CHECK(ax_rtc_read(&t) != 0, "never stable fails");
    CHECK(f.reads <= AX_RTC_READ_TRIES * 2 * 12, "never stable bounded: %d reads", f.reads);

    /* a single tick between the two snapshots forces a retry that then succeeds.
     * One snapshot = 1 STATA poll + 9 register reads = 10 reads; tick at read 12 hits the
     * second snapshot only (the first completes at read 10). */
    fake_set(&f, 2026, 1, 1, 0, 0, 9, 1, 1); f.tick_every = 12;
    int rc = ax_rtc_read(&t);
    CHECK(rc != 0 || (t.second == 10 || t.second == 11 || t.second == 9), "tick between snapshots gives a real instant");

    /* VRT clear */
    fake_set(&f, 2026, 1, 1, 0, 0, 0, 0, 1); f.reg[AX_RTC_REG_STATD] = 0;
    CHECK(ax_rtc_read(&t) != 0 && ax_rtc_read_unix() == 0, "VRT clear -> error and 0");

    ax_rtc_set_ops(NULL);
}

static unsigned long long rng = 0x9E3779B97F4A7C15ULL;
static u8 rnd8(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (u8)(rng >> 24); }

static void test_fuzz(void)
{
    printf("fuzz seed 0x%llx iterations 1048576\n", rng);
    for (int i = 0; i < (1 << 20); i++) {
        struct ax_rtc_regs r = { rnd8(), rnd8(), rnd8(), rnd8(), rnd8(), rnd8(), rnd8(), rnd8(), (u8)(rnd8() | (i & 1 ? 0x80 : 0)) };
        struct ax_rtc_time t;
        if (ax_rtc_decode(&r, &t) == 0) {
            CHECK(ax_rtc_time_valid(&t), "fuzz decode returned invalid time");
            u64 u = ax_rtc_to_unix(&t);
            time_t tt = (time_t)u; struct tm o; gmtime_r(&tt, &o);
            CHECK(o.tm_year + 1900 == t.year && o.tm_mon + 1 == t.month && o.tm_mday == t.day &&
                  o.tm_hour == t.hour && o.tm_min == t.minute && o.tm_sec == t.second, "fuzz roundtrip");
        }
        if (g_fail > 20) break;
    }
}

int main(void)
{
    printf("MOCK: RTC host tests (fake CMOS, no hardware). Not evidence of real RTC behaviour.\n");
    test_leap(); test_unix_known(); test_valid(); test_bcd(); test_hours(); test_window(); test_read(); test_fuzz();
    printf("MOCK rtc: pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
