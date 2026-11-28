/* SPDX-License-Identifier: GPL-3.0-only */
/* CMOS RTC access and consistent read. Pure decoding is in rtc_decode.c. */
#include <ax/types.h>
#include <ax/rtc.h>

#ifndef AX_RTC_HOST
#include <ax/cpu.h>
#include <ax/printk.h>

static u8 port_read(void *ctx, u8 idx)
{
    (void)ctx;
    ax_outb(0x70, idx & 0x7F);  /* bit 7 clear: NMI stays enabled */
    return ax_inb(0x71);
}
static const struct ax_rtc_ops default_ops = { port_read, 0 };
#define DEFAULT_OPS (&default_ops)
#else
#define DEFAULT_OPS ((const struct ax_rtc_ops *)0)
#endif

static const struct ax_rtc_ops *g_ops = DEFAULT_OPS;

void ax_rtc_set_ops(const struct ax_rtc_ops *ops)
{
    g_ops = ops ? ops : DEFAULT_OPS;
}

static u8 rd(u8 idx)
{
    return g_ops->read(g_ops->ctx, idx);
}

/* Wait for UIP clear. Returns 0, or -1 if it stays set for AX_RTC_UIP_POLLS reads. */
static int wait_uip_clear(void)
{
    for (int i = 0; i < AX_RTC_UIP_POLLS; i++)
        if (!(rd(AX_RTC_REG_STATA) & AX_RTC_STATA_UIP))
            return 0;
    return -1;
}

static int snapshot(struct ax_rtc_regs *r)
{
    if (wait_uip_clear() != 0)
        return -1;
    r->stat_b = rd(AX_RTC_REG_STATB);
    r->stat_d = rd(AX_RTC_REG_STATD);
    r->sec = rd(AX_RTC_REG_SEC);
    r->min = rd(AX_RTC_REG_MIN);
    r->hour = rd(AX_RTC_REG_HOUR);
    r->day = rd(AX_RTC_REG_DAY);
    r->mon = rd(AX_RTC_REG_MON);
    r->year = rd(AX_RTC_REG_YEAR);
    r->century = rd(AX_RTC_REG_CENTURY);
    return 0;
}

static bool same(const struct ax_rtc_regs *a, const struct ax_rtc_regs *b)
{
    return a->sec == b->sec && a->min == b->min && a->hour == b->hour && a->day == b->day &&
           a->mon == b->mon && a->year == b->year && a->century == b->century &&
           a->stat_b == b->stat_b && a->stat_d == b->stat_d;
}

int ax_rtc_read(struct ax_rtc_time *out)
{
    if (!g_ops)
        return -1;
    for (int i = 0; i < AX_RTC_READ_TRIES; i++) {
        struct ax_rtc_regs a, b;
        if (snapshot(&a) != 0)
            return -1;  /* stuck UIP: retrying will not help */
        if (snapshot(&b) != 0)
            return -1;
        if (same(&a, &b)) {
            int rc = ax_rtc_decode(&a, out);
#ifndef AX_RTC_HOST
            static bool logged;
            if (rc == 0 && !logged && ax_rtc_century_disagrees(&a, out->year)) {
                logged = true;
                printk("rtc: century byte 0x%02x disagrees with window year %u (using window)\n",
                       a.century, out->year);
            }
#endif
            return rc;
        }
    }
    return -1;
}

u64 ax_rtc_read_unix(void)
{
    struct ax_rtc_time t;
    if (ax_rtc_read(&t) != 0)
        return 0;
    return ax_rtc_to_unix(&t);
}
