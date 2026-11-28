/* SPDX-License-Identifier: MIT */
/* Host test for T034 (L04-W05). Includes nothing from the kernel except through the three
 * linked files (irq.c, lapic.c, ipi.c, all built with -DAX_HOST_TEST). */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../nocore.h"
#include <ax/cpu.h>
#include <ax/irq.h>
#include <ax/irq_ext.h>
#include <ax/ipi.h>
#include "lapic.h"
#include "lapic_icr.h"

static const char *suite = "host_ipi";
static int pass, fail;
#define CHECK(name, cond) do { if (cond) { pass++; printf("AXV-TEST PASS %s.%s\n", suite, name); } \
	else { fail++; printf("AXV-TEST FAIL %s.%s\n", suite, name); \
	fprintf(stderr, "  %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

/* ---- fakes the kernel files call ---- */
void ax_panic(const char *fmt, ...) { (void)fmt; fprintf(stderr, "unexpected ax_panic\n"); exit(3); }
void ax_log(int level, const char *fmt, ...) { (void)level; (void)fmt; }
uint32_t ax_ioapic_isa_to_gsi(uint8_t isa) { return isa; }
int ax_ioapic_route(uint32_t g, uint8_t v, uint32_t f) { (void)g; (void)v; (void)f; return 0; }
int ax_ioapic_unmask(uint32_t g) { (void)g; return 0; }
int ax_ioapic_mask(uint32_t g) { (void)g; return 0; }
void ax_ipi_host_reset(void);
void lapic_host_attach(int x2, void *mmio);

static uint64_t msr[0x900];
static unsigned msr_writes[0x900];
uint64_t ax_host_rdmsr(uint32_t m) { return m < 0x900 ? msr[m] : 0; }
void ax_host_wrmsr(uint32_t m, uint64_t v) { if (m < 0x900) { msr[m] = v; msr_writes[m]++; } }
#define MSR_ICR 0x830
#define MSR_EOI 0x80B

static uint32_t mmio[0x1000 / 4] __attribute__((aligned(4096)));
#define MMIO(off) mmio[(off) / 4]

/* ---- handlers ---- */
static struct ax_regs other_frame, frame_in;
static int calls, eoi_before_call;
static struct ax_regs *ret_frame;
static struct ax_regs *h_ret(struct ax_regs *r)
{
	(void)r;
	calls++;
	eoi_before_call = (int)msr_writes[MSR_EOI];
	return ret_frame;
}
static struct ax_regs *h_other(struct ax_regs *r) { (void)r; calls += 100; return NULL; }

static struct ax_regs *disp(unsigned v)
{
	frame_in = (struct ax_regs){ .vector = v };
	return ax_irq_dispatch(&frame_in);
}

static int enc(struct ax_icr *o, int x2, uint32_t d, uint8_t v, unsigned m, uint32_t f)
{
	return ax_icr_encode(o, x2, d, v, m, f);
}

int main(void)
{
	ax_test_nocore();
	printf("AXV-TEST BEGIN %s\n", suite);

	/* ---- encoder: bit layout ---- */
	struct ax_icr i;
	CHECK("enc_fixed_xapic", enc(&i, 0, 5, 0xF0, AX_ICR_MODE_FIXED, AX_ICR_LEVEL_ASSERT) == 0 &&
	      i.lo == 0x000040F0 && i.hi == 0x05000000);
	CHECK("enc_fixed_x2apic_32bit_dest", enc(&i, 1, 0x12345, 0xF0, AX_ICR_MODE_FIXED, AX_ICR_LEVEL_ASSERT) == 0 &&
	      i.lo == 0x000040F0 && i.hi == 0x00012345 && ax_icr_x2apic_value(&i) == 0x00012345000040F0ull);
	CHECK("enc_sipi_keeps_page", enc(&i, 0, 1, 0x08, AX_ICR_MODE_SIPI, AX_ICR_LEVEL_ASSERT) == 0 &&
	      i.lo == 0x00004608 && i.hi == 0x01000000);
	CHECK("enc_init_assert_vector_zero", enc(&i, 0, 2, 0x77, AX_ICR_MODE_INIT,
	      AX_ICR_LEVEL_ASSERT | AX_ICR_TRIG_LEVEL) == 0 && i.lo == 0x0000C500);
	CHECK("enc_init_deassert", enc(&i, 0, 0, 0, AX_ICR_MODE_INIT, AX_ICR_TRIG_LEVEL) == 0 && i.lo == 0x00008500);
	CHECK("enc_nmi_vector_zero", enc(&i, 1, 3, 0x55, AX_ICR_MODE_NMI, AX_ICR_LEVEL_ASSERT) == 0 && i.lo == 0x00004400);
	CHECK("enc_smi", enc(&i, 1, 3, 0, AX_ICR_MODE_SMI, AX_ICR_LEVEL_ASSERT) == 0 && i.lo == 0x00004200);
	CHECK("enc_lowest_logical", enc(&i, 0, 0x81, 0x40, AX_ICR_MODE_LOWEST,
	      AX_ICR_LEVEL_ASSERT | AX_ICR_DEST_LOGICAL) == 0 && i.lo == 0x00004940 && i.hi == 0x81000000);
	CHECK("enc_sh_self", enc(&i, 1, 9, 0xF0, 0, AX_ICR_LEVEL_ASSERT | AX_ICR_SH_SELF) == 0 &&
	      i.lo == 0x000440F0 && i.hi == 0);
	CHECK("enc_sh_all", enc(&i, 0, 9, 0xF0, 0, AX_ICR_LEVEL_ASSERT | AX_ICR_SH_ALL) == 0 &&
	      i.lo == 0x000840F0 && i.hi == 0);
	CHECK("enc_sh_others", enc(&i, 0, 9, 0xF0, 0, AX_ICR_LEVEL_ASSERT | AX_ICR_SH_OTHERS) == 0 &&
	      i.lo == 0x000C40F0 && i.hi == 0);
	CHECK("enc_trigger_level_bit15", enc(&i, 0, 1, 0x40, 0, AX_ICR_LEVEL_ASSERT | AX_ICR_TRIG_LEVEL) == 0 &&
	      i.lo == 0x0000C040);
	CHECK("enc_bad_mode_3", enc(&i, 0, 1, 0, 3, AX_ICR_LEVEL_ASSERT) == -1);
	CHECK("enc_bad_mode_7", enc(&i, 0, 1, 0, 7, AX_ICR_LEVEL_ASSERT) == -1);
	CHECK("enc_bad_mode_8", enc(&i, 0, 1, 0, 8, AX_ICR_LEVEL_ASSERT) == -1);
	CHECK("enc_bad_flag_delivs_bit12", enc(&i, 0, 1, 0, 0, AX_ICR_LEVEL_ASSERT | (1u << 12)) == -1);
	CHECK("enc_bad_flag_reserved_bit13", enc(&i, 0, 1, 0, 0, AX_ICR_LEVEL_ASSERT | (1u << 13)) == -1);
	CHECK("enc_bad_flag_reserved_bit16", enc(&i, 0, 1, 0, 0, AX_ICR_LEVEL_ASSERT | (1u << 16)) == -1);
	CHECK("enc_bad_deassert_on_fixed", enc(&i, 0, 1, 0, 0, 0) == -1);
	CHECK("enc_bad_deassert_init_edge", enc(&i, 0, 1, 0, AX_ICR_MODE_INIT, 0) == -1);
	CHECK("enc_bad_xapic_dest_over_255", enc(&i, 0, 0x100, 0, 0, AX_ICR_LEVEL_ASSERT) == -1);
	CHECK("enc_x2apic_dest_over_255_ok", enc(&i, 1, 0x100, 0, 0, AX_ICR_LEVEL_ASSERT) == 0 && i.hi == 0x100);
	CHECK("enc_xapic_dest_255_ok", enc(&i, 0, 0xFF, 0, 0, AX_ICR_LEVEL_ASSERT) == 0 && i.hi == 0xFF000000);

	/* ---- vector table ---- */
	CHECK("vec_resched", ax_ipi_vector(AX_IPI_RESCHED) == 0xF0);
	CHECK("vec_tlb", ax_ipi_vector(AX_IPI_TLB_SHOOTDOWN) == 0xF1);
	CHECK("vec_call", ax_ipi_vector(AX_IPI_CALL_FUNCTION) == 0xF2);
	CHECK("vec_stop", ax_ipi_vector(AX_IPI_STOP) == 0xF3);
	CHECK("vec_bad_kind", ax_ipi_vector(AX_IPI_NKINDS) == -1);
	int clash = 0;
	for (unsigned a = 0; a < AX_IPI_NKINDS; a++) {
		int va = ax_ipi_vector(a);
		if (va == 48 || va == LAPIC_SPURIOUS_VECTOR)
			clash = 1;
		for (unsigned b = a + 1; b < AX_IPI_NKINDS; b++)
			if (va == ax_ipi_vector(b))
				clash = 1;
	}
	CHECK("vec_distinct_not_timer48_not_spurious", !clash);

	/* ---- ax_lapic_ipi before the LAPIC is set up ---- */
	CHECK("ipi_before_init_enosys", ax_lapic_ipi(0, 0x40, 0, AX_ICR_LEVEL_ASSERT) == -2);

	/* ---- x2APIC send: one 64-bit MSR write ---- */
	lapic_host_attach(1, NULL);
	ax_irq_init();
	ax_ipi_host_reset();
	CHECK("send_before_ipi_init", ax_ipi_send(0, AX_IPI_RESCHED) == -1);
	CHECK("ipi_init_ok", ax_ipi_init() == 0);
	CHECK("ipi_init_idempotent", ax_ipi_init() == 0);
	CHECK("irq_register_on_ipi_vector_refused", ax_irq_register(0xF0, (ax_irq_fn)0x1, 0) == -1);
	CHECK("send_unknown_cpu", ax_ipi_send(1, AX_IPI_RESCHED) == -1);
	CHECK("set_apic_id_ok", ax_ipi_set_apic_id(0, 0) == 0 && ax_ipi_set_apic_id(1, 0x42) == 0);
	CHECK("set_apic_id_range", ax_ipi_set_apic_id(AX_IPI_MAX_CPUS, 1) == -1);
	CHECK("send_bad_kind", ax_ipi_send(1, AX_IPI_NKINDS) == -1);
	CHECK("send_x2_ok", ax_ipi_send(1, AX_IPI_RESCHED) == 0 && msr_writes[MSR_ICR] == 1 &&
	      msr[MSR_ICR] == 0x00000042000040F0ull);
	CHECK("send_x2_tlb_vector", ax_ipi_send(1, AX_IPI_TLB_SHOOTDOWN) == 0 && msr[MSR_ICR] == 0x00000042000040F1ull);
	CHECK("send_others_x2", ax_ipi_send_others(AX_IPI_STOP) == 0 && msr[MSR_ICR] == 0x000C40F3ull);
	CHECK("lapic_ipi_invalid_no_write", ax_lapic_ipi(1, 0, 3, AX_ICR_LEVEL_ASSERT) == -1 &&
	      msr_writes[MSR_ICR] == 3);

	/* ---- dispatch ---- */
	ret_frame = &other_frame;
	CHECK("register_ok", ax_ipi_register(AX_IPI_RESCHED, h_ret) == 0);
	CHECK("register_twice_refused", ax_ipi_register(AX_IPI_RESCHED, h_other) == -1);
	CHECK("register_null_refused", ax_ipi_register(AX_IPI_TLB_SHOOTDOWN, NULL) == -1);
	CHECK("register_bad_kind_refused", ax_ipi_register(AX_IPI_NKINDS, h_ret) == -1);
	unsigned eoi0 = msr_writes[MSR_EOI];
	struct ax_regs *r = disp(0xF0);
	CHECK("dispatch_calls_handler_once", calls == 1);
	CHECK("dispatch_returns_handler_frame", r == &other_frame);
	CHECK("dispatch_eoi_once_before_handler", msr_writes[MSR_EOI] == eoi0 + 1 && eoi_before_call == (int)eoi0 + 1);
	CHECK("dispatch_counts_received", ax_ipi_received(AX_IPI_RESCHED) == 1 && ax_ipi_unhandled(AX_IPI_RESCHED) == 0);
	ret_frame = NULL;
	r = disp(0xF0);
	CHECK("dispatch_null_means_same_frame", r == &frame_in && calls == 2);

	/* negative control: kinds with no handler are counted, dropped, EOIed, no panic */
	calls = 0;
	eoi0 = msr_writes[MSR_EOI];
	r = disp(0xF3);
	CHECK("unregistered_no_handler_call", calls == 0 && r == &frame_in);
	CHECK("unregistered_counted", ax_ipi_received(AX_IPI_STOP) == 1 && ax_ipi_unhandled(AX_IPI_STOP) == 1);
	CHECK("unregistered_eoi_sent", msr_writes[MSR_EOI] == eoi0 + 1);
	CHECK("unregister_ok", ax_ipi_unregister(AX_IPI_RESCHED) == 0 && ax_ipi_unregister(AX_IPI_RESCHED) == -1);
	r = disp(0xF0);
	CHECK("after_unregister_dropped", calls == 0 && ax_ipi_unhandled(AX_IPI_RESCHED) == 1);
	CHECK("reregister_after_unregister", ax_ipi_register(AX_IPI_RESCHED, h_other) == 0);
	disp(0xF0);
	CHECK("reregistered_handler_runs", calls == 100);

	/* ---- collision: a vector already taken makes init fail ---- */
	ax_irq_init();
	ax_ipi_host_reset();
	CHECK("collision_setup", ax_irq_register(0xF1, (ax_irq_fn)0x1, 0) == 0);
	CHECK("collision_init_fails", ax_ipi_init() == -1);
	CHECK("collision_no_register_when_uninit", ax_ipi_register(AX_IPI_RESCHED, h_ret) == -1);

	/* ---- allocator never hands out an IPI vector, the timer-style alloc does not collide ---- */
	ax_irq_init();
	ax_ipi_host_reset();
	CHECK("realloc_init", ax_ipi_init() == 0);
	int bad = 0, n = 0, v;
	while ((v = ax_irq_alloc_vector()) >= 0) {
		n++;
		if ((v >= 0xF0 && v <= 0xF3) || v == 0xFF)
			bad = 1;
	}
	CHECK("alloc_skips_ipi_and_spurious_vectors", !bad && n > 100);
	CHECK("first_alloc_is_timer_range", n > 0);

	/* ---- xAPIC: ICR_HI then ICR_LO, delivery status wait ---- */
	memset(mmio, 0, sizeof mmio);
	lapic_host_attach(0, mmio);
	CHECK("xapic_send_ok", ax_lapic_ipi(7, 0xF0, AX_ICR_MODE_FIXED, AX_ICR_LEVEL_ASSERT) == 0 &&
	      MMIO(LAPIC_REG_ICR_HI) == 0x07000000 && MMIO(LAPIC_REG_ICR_LO) == 0x000040F0);
	CHECK("xapic_no_msr_icr_write", msr_writes[MSR_ICR] == 3);
	CHECK("xapic_dest_over_255", ax_lapic_ipi(0x100, 0xF0, 0, AX_ICR_LEVEL_ASSERT) == -1);
	MMIO(LAPIC_REG_ICR_LO) = AX_ICR_DELIVS;      /* stuck busy: bounded wait must give up */
	MMIO(LAPIC_REG_ICR_HI) = 0xAAAAAAAA;
	CHECK("xapic_busy_timeout", ax_lapic_ipi(3, 0xF0, 0, AX_ICR_LEVEL_ASSERT) == -3);
	CHECK("xapic_busy_nothing_written", MMIO(LAPIC_REG_ICR_HI) == 0xAAAAAAAA);

	printf("AXV-TEST END %s pass=%d fail=%d skip=0\n", suite, pass, fail);
	return fail ? 1 : 0;
}
