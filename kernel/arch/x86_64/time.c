/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn time API (T006, L04-W11).
 * Monotonic clock: TSC scaled by W09's calibrated frequency when available,
 * otherwise tick count from W08's LAPIC timer (resolution = 1/hz). */
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/refclk.h>
#include <ax/lapic_timer.h>
#include <ax/time.h>

#define NS_PER_SEC    1000000000ull

static uint64_t tsc_base;   /* TSC value at ax_timer_init */
static uint64_t tsc_hz;     /* 0 => fall back to tick-based time */
static uint64_t last_ns;    /* enforce monotonicity across CPUs/readers */
static int      inited;
static uint64_t unix_base;  /* RTC seconds since 1970 at ax_timer_init, 0 = unknown */
static uint64_t mono_base;  /* ax_time_ns() when the RTC was read */

/* L01's RTC driver (ax/rtc.h). Weak so the tree links without it. */
extern uint64_t ax_rtc_read_unix(void) __attribute__((weak));
static struct ax_regs *(*volatile tick_hook)(struct ax_regs *);

void ax_timer_set_tick_hook(struct ax_regs *(*hook)(struct ax_regs *frame))
{
    __atomic_store_n(&tick_hook, hook, __ATOMIC_RELEASE);
}

/* Called by W08's tick handler after it bumps its counter. Returns the frame
 * to resume: the hook's choice (scheduler, L05) or the interrupted frame. */
struct ax_regs *ax_time_tick(struct ax_regs *frame)
{
    struct ax_regs *(*h)(struct ax_regs *) =
        __atomic_load_n(&tick_hook, __ATOMIC_ACQUIRE);
    return h ? h(frame) : frame;
}

void ax_timer_init(void)
{
    if (ax_clock_init() == 0) {
        tsc_hz = ax_tsc_hz();
        /* A non-invariant TSC may stop or change rate; do not trust it. */
        if (!ax_tsc_invariant())
            tsc_hz = 0;
    }
    tsc_base = ax_rdtsc();
    ax_lapic_timer_init(); /* 100 Hz default, must follow ax_clock_init */
    inited = 1;

    /* Read the RTC once, here: it is slow port I/O with update-in-progress
     * waits, so ax_time_now() must not touch it. Accuracy is about one second
     * (the RTC has 1 s resolution). */
    unix_base = ax_rtc_read_unix ? ax_rtc_read_unix() : 0;
    mono_base = ax_time_ns();
}

void ax_timer_set_hz(uint32_t hz)
{
    if (hz == 0)
        return;
    ax_lapic_timer_set_hz(hz);
}

uint32_t ax_timer_hz(void)
{
    return ax_lapic_timer_hz();
}

uint64_t ax_ticks(void)
{
    return ax_lapic_timer_ticks();
}

uint64_t ax_time_ns(void)
{
    uint64_t ns;

    if (!inited)
        return 0;
    if (tsc_hz) {
        /* 64-bit only (no libgcc __udivti3 in the kernel); no overflow:
         * rem < tsc_hz <= ~10^10, rem * 10^9 < 2^64. */
        uint64_t d = ax_rdtsc() - tsc_base;
        ns = (d / tsc_hz) * NS_PER_SEC + (d % tsc_hz) * NS_PER_SEC / tsc_hz;
    } else {
        /* Coarse; if hz changed at runtime this fallback is approximate. */
        { uint32_t hz = ax_lapic_timer_hz(); ns = hz ? ax_ticks() * (NS_PER_SEC / hz) : 0; }
    }

    /* Monotonic: never return less than a value already handed out. */
    uint64_t prev = __atomic_load_n(&last_ns, __ATOMIC_RELAXED);
    while (ns > prev) {
        if (__atomic_compare_exchange_n(&last_ns, &prev, ns, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return ns;
    }
    return prev;
}

void ax_delay_us(uint64_t us)
{
    if (tsc_hz) {
        uint64_t cycles = (us / 1000000u) * tsc_hz +
                          (us % 1000000u) * tsc_hz / 1000000u;
        uint64_t start = ax_rdtsc();
        while (ax_rdtsc() - start < cycles)
            __builtin_ia32_pause();
        return;
    }
    /* Not calibrated yet (before ax_timer_init, or no usable TSC): wall-time
     * delay through the reference clock (W09), which uses the PIT until the TSC
     * is calibrated and works with interrupts on or off. It takes 32-bit
     * microseconds, so go in chunks. Never returns early. */
    while (us) {
        uint32_t chunk = us > 10000u ? 10000u : (uint32_t)us;
        ax_refclk_delay_us(chunk);
        us -= chunk;
    }
}

/* Wall-clock time: seconds since 1970-01-01 00:00:00 UTC, 0 if unknown (no RTC
 * driver, or the RTC read failed). = RTC value read at ax_timer_init plus the
 * monotonic time elapsed since. The elapsed ns/1e9 is one 64-bit division by a
 * constant; a 32-bit port (i686) must provide __udivdi3 or use a reciprocal. */
uint64_t ax_time_now(void)
{
    if (!unix_base)
        return 0;
    return unix_base + (ax_time_ns() - mono_base) / NS_PER_SEC;
}
