/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Local APIC driver: xAPIC (MMIO via HHDM) and x2APIC (MSR) modes.
 * T006, L04-W05. See lapic.h for the interface.
 *
 * Self contained on purpose: private rdmsr/wrmsr/cpuid so it builds before ax/cpu.h lands.
 * ax_irq_eoi() is defined here (the LAPIC is the only EOI target on the APIC path).
 */
#include "lapic.h"
#include "lapic_icr.h"
#include <stddef.h>
#include <ax/mmio.h>
#include <ax/log.h>   /* ax_log, ax_panic (L06) */

#define MSR_APIC_BASE      0x1B
#define APIC_BASE_BSP      (1ull << 8)
#define APIC_BASE_EXTD     (1ull << 10)
#define APIC_BASE_ENABLE   (1ull << 11)
#define APIC_BASE_ADDR     0x000FFFFFFFFFF000ull
#define MSR_X2APIC_BASE    0x800

#define CPUID1_EDX_APIC    (1u << 9)
#define CPUID1_ECX_X2APIC  (1u << 21)

/* T005 implements this (declared in ax/mmio.h): map `len` bytes of MMIO at `phys`
 * uncached and return the virtual address, or NULL. Weak so this links before T005 lands;
 * then xAPIC mode returns an error instead of touching an unmapped page. */
extern void *ax_mmio_map(uint64_t phys, size_t len) __attribute__((weak));  /* redeclares ax/mmio.h, adds weak */
/* TEMPORARY (L04 ruling): remove the weak redeclaration above when T005 lands and L04 says so. */

static volatile uint8_t *lapic_mmio;     /* HHDM virtual address, xAPIC mode */
static uint64_t lapic_phys;
static bool     x2apic;
static bool     ready;
static volatile uint64_t spurious_count;

#ifdef AX_HOST_TEST
/* Host unit tests (tests/host/test_ipi.c) include this file with a fake LAPIC: MSRs go to
 * ax_host_rdmsr/ax_host_wrmsr, MMIO is a plain buffer, no privileged instruction runs. */
extern uint64_t ax_host_rdmsr(uint32_t msr);
extern void ax_host_wrmsr(uint32_t msr, uint64_t v);
static inline uint64_t rdmsr_(uint32_t msr) { return ax_host_rdmsr(msr); }
static inline void wrmsr_(uint32_t msr, uint64_t v) { ax_host_wrmsr(msr, v); }
static inline void cpuid_(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    (void)leaf; *a = *b = *c = *d = 0;
}
static inline uint64_t irq_save_(void) { return 0; }
static inline void irq_restore_(uint64_t f) { (void)f; }
static inline void cpu_relax_(void) { }
static inline void mfence_(void) { }
#else
static inline uint64_t rdmsr_(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr_(uint32_t msr, uint64_t v)
{
    __asm__ volatile("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}

static inline void cpuid_(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static inline uint64_t irq_save_(void)
{
    uint64_t f;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void irq_restore_(uint64_t f)
{
    if (f & (1u << 9))
        __asm__ volatile("sti" ::: "memory");
}
static inline void cpu_relax_(void) { __asm__ volatile("pause" ::: "memory"); }
static inline void mfence_(void) { __asm__ volatile("mfence" ::: "memory"); }
#endif

uint32_t lapic_read(uint32_t off)
{
    if (!ready)
        ax_panic("lapic: register read before lapic_init");
    if (x2apic)
        return (uint32_t)rdmsr_(MSR_X2APIC_BASE + (off >> 4));
    return *(volatile uint32_t *)(lapic_mmio + off);
}

void lapic_write(uint32_t off, uint32_t val)
{
    if (!ready)
        ax_panic("lapic: register write before lapic_init");
    if (x2apic)
        wrmsr_(MSR_X2APIC_BASE + (off >> 4), val);
    else
        *(volatile uint32_t *)(lapic_mmio + off) = val;
}

bool     lapic_is_x2apic(void)   { return x2apic; }
uint64_t lapic_phys_base(void)   { return x2apic ? 0 : lapic_phys; }
uint32_t lapic_version(void)     { return lapic_read(LAPIC_REG_VER); }

uint32_t lapic_id(void)
{
    uint32_t id = lapic_read(LAPIC_REG_ID);
    return x2apic ? id : (id >> 24);
}

/* Signal end of interrupt for the current vector. Not for the spurious vector. */
void ax_irq_eoi(void)
{
    lapic_write(LAPIC_REG_EOI, 0);
}

void lapic_spurious_note(void)   { spurious_count++; }
uint64_t lapic_spurious_count(void) { return spurious_count; }

void lapic_set_nmi(uint8_t lint, uint16_t madt_flags)
{
    uint32_t v = LAPIC_LVT_NMI;
    if ((madt_flags & 3) == 3) v |= (1u << 13);   /* active low */
    if (((madt_flags >> 2) & 3) == 3) v |= (1u << 15); /* level triggered */
    lapic_write(lint ? LAPIC_REG_LVT_LINT1 : LAPIC_REG_LVT_LINT0, v);
}

/*
 * Idempotent by design: makes no assumption about the state the bootloader left.
 * Limine base revision 4 leaves the LAPIC as firmware had it. Revision 5+ (L06 may move to
 * it) hands over every CPU's LAPIC already enabled (SVR 0x1FF, TPR 0, LVTs masked, MADT NMI
 * entries configured but masked). Both work because we (1) only set APIC_BASE enable/EXTD
 * bits that are missing (xAPIC -> x2APIC on an enabled APIC is a legal transition),
 * (2) re-mask every LVT, (3) write TPR and the whole SVR (enable | spurious vector 0xFF)
 * rather than OR-ing into it, (4) leave LINT0/LINT1 masked: only lapic_set_nmi(), called
 * from the MADT glue, unmasks the NMI entries we intend.
 */
void lapic_enable_this_cpu(void)
{
    uint64_t base = rdmsr_(MSR_APIC_BASE);
    if (!(base & APIC_BASE_ENABLE) || (x2apic && !(base & APIC_BASE_EXTD))) {
        base |= APIC_BASE_ENABLE;
        if (x2apic) base |= APIC_BASE_EXTD;
        wrmsr_(MSR_APIC_BASE, base);
    }

    /* Mask every LVT entry first, then accept all priorities, then software enable. */
    lapic_write(LAPIC_REG_LVT_TIMER, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_REG_LVT_THERM, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_REG_LVT_PERF,  LAPIC_LVT_MASKED);
    lapic_write(LAPIC_REG_LVT_LINT0, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_REG_LVT_LINT1, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_REG_LVT_ERROR, LAPIC_LVT_MASKED);
    if (((lapic_read(LAPIC_REG_VER) >> 16) & 0xFF) >= 6)   /* CMCI present */
        lapic_write(LAPIC_REG_LVT_CMCI, LAPIC_LVT_MASKED);

    lapic_write(LAPIC_REG_TPR, 0);
    lapic_write(LAPIC_REG_SVR, LAPIC_SVR_ENABLE | LAPIC_SPURIOUS_VECTOR);

    /* Clear any stale error status (xAPIC needs two writes, x2APIC one). */
    lapic_write(LAPIC_REG_ESR, 0);
    if (!x2apic) lapic_write(LAPIC_REG_ESR, 0);
}

int lapic_init(uint64_t hhdm_offset, uint64_t madt_phys, uint32_t flags)
{
    uint32_t a, b, c, d;
    (void)hhdm_offset;   /* unused: the HHDM does not map MMIO */
    cpuid_(1, &a, &b, &c, &d);
    if (!(d & CPUID1_EDX_APIC))
        return -1;

    uint64_t base = rdmsr_(MSR_APIC_BASE);
    bool want_x2 = (c & CPUID1_ECX_X2APIC) && !(flags & LAPIC_INIT_FORCE_XAPIC);

    if (base & APIC_BASE_EXTD) {
        /* Firmware already left us in x2APIC mode; xAPIC cannot be re-entered without
         * disabling first, so honour it unless FORCE_XAPIC (then disable and re-enable). */
        if (flags & LAPIC_INIT_FORCE_XAPIC) {
            wrmsr_(MSR_APIC_BASE, base & ~(APIC_BASE_EXTD | APIC_BASE_ENABLE));
            base = rdmsr_(MSR_APIC_BASE);
        } else {
            want_x2 = true;
        }
    }

    x2apic = want_x2;
    if (!x2apic) {
        uint64_t msr_base = base & APIC_BASE_ADDR;
        lapic_phys = madt_phys ? madt_phys : msr_base;
        if (!lapic_phys)
            return -2;
        if (lapic_phys != msr_base) {          /* make the CPU decode the address we map */
            base = (base & ~APIC_BASE_ADDR) | (lapic_phys & APIC_BASE_ADDR);
            wrmsr_(MSR_APIC_BASE, base);
        }
        /* Limine's HHDM does NOT map MMIO (W09 hit a triple fault on HPET), and LAPIC MMIO
         * must be uncached anyway. So never touch hhdm+phys: ask the MMIO mapper (T005,
         * ax/mmio.h) and fail cleanly if it is not there. */
        if (!ax_mmio_map)
            return -3;
        void *m = ax_mmio_map(lapic_phys, 0x1000);
        if (!m)
            return -3;
        lapic_mmio = (volatile uint8_t *)m;
    } else {
        lapic_phys = 0;
    }

    ready = true;   /* mode and mapping are settled; register access is now valid */
    lapic_enable_this_cpu();
    return 0;
}

/*
 * Send an IPI (T034). Returns 0, -1 invalid request (see ax_icr_encode), -2 LAPIC not
 * initialised, -3 xAPIC delivery status stuck busy (timeout; nothing, or possibly the
 * IPI itself, was sent: the caller must treat the target as unreachable).
 *
 * xAPIC: wait for the previous send to finish, write ICR_HI then ICR_LO with interrupts off
 * (an IPI sent from an interrupt handler between the two writes would otherwise change the
 * destination), then wait for delivery status to clear. Both waits are bounded.
 * x2APIC: one 64-bit wrmsr to 0x830; no delivery status exists. An mfence goes first so
 * earlier stores (e.g. a queued work item) are visible before the IPI, because WRMSR to the
 * ICR is not serialising. That ordering rule, the ICR layout and the xAPIC "write ICR_HI then
 * ICR_LO" order are FROM MEMORY of the SDM, UNVERIFIED AGAINST THE MANUAL.
 */
#define ICR_SPIN_MAX 1000000u

static int icr_wait_idle(void)
{
    for (unsigned n = 0; n < ICR_SPIN_MAX; n++) {
        if (!(lapic_read(LAPIC_REG_ICR_LO) & AX_ICR_DELIVS))
            return 0;
        cpu_relax_();
    }
    return -1;
}

int ax_lapic_ipi(uint32_t dest_apic_id, uint8_t vector, unsigned mode, uint32_t flags)
{
    struct ax_icr icr;
    if (!ready)
        return -2;
    if (ax_icr_encode(&icr, x2apic, dest_apic_id, vector, mode, flags))
        return -1;
    int rc = 0;
    uint64_t f = irq_save_();
    if (x2apic) {
        mfence_();
        wrmsr_(MSR_X2APIC_BASE + (LAPIC_REG_ICR_LO >> 4), ax_icr_x2apic_value(&icr));
    } else if (icr_wait_idle()) {
        rc = -3;
    } else {
        lapic_write(LAPIC_REG_ICR_HI, icr.hi);
        lapic_write(LAPIC_REG_ICR_LO, icr.lo);
        if (icr_wait_idle())
            rc = -3;
    }
    irq_restore_(f);
    return rc;
}

#ifdef AX_HOST_TEST
/* Put the driver into a settled state without touching MSRs/CPUID (host tests only). */
void lapic_host_attach(int x2, void *mmio)
{
    x2apic = x2 != 0;
    lapic_mmio = (volatile uint8_t *)mmio;
    ready = true;
}
#endif

/* ---- Entry points used by arch_init (arch_internal.h) and ax/irq.h ---- */

#define LAPIC_LOG(...) ax_log(AX_LOG_INFO, __VA_ARGS__)

/* Provided by W06's MADT code once it exports the parsed LAPIC base (physical, with the
 * type 5 override applied). Weak so lapic.c links before that exists: absent or 0 means
 * "fall back to IA32_APIC_BASE". */
extern uint64_t ax_acpi_lapic_base(void) __attribute__((weak));

/* BSP init: the MADT must already be parsed and the 8259 disabled. */
void ax_lapic_init(uint64_t hhdm_offset)
{
    uint64_t madt = ax_acpi_lapic_base ? ax_acpi_lapic_base() : 0;
    int rc = lapic_init(hhdm_offset, madt, 0);
    if (rc == -3)
        ax_panic("lapic: xAPIC mode needs ax_mmio_map() (T005) and this CPU/VM does not expose "
                 "x2APIC; run QEMU with -cpu host (KVM) or -cpu max (TCG)");
    if (rc)
        ax_panic("lapic: init failed (%d): no usable local APIC", rc);
    LAPIC_LOG("lapic: mode=%s id=%u ver=0x%x", lapic_is_x2apic() ? "x2apic" : "xapic",
              (unsigned)lapic_id(), (unsigned)lapic_version());
}

uint32_t ax_lapic_id(void)
{
    return lapic_id();
}
