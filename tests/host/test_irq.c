/* SPDX-License-Identifier: MIT */
#include "axtest.h"
#ifndef HAVE_IRQ
int run_irq(void)
{
    AXT_BEGIN("host_irq");
    AXT_SKIP("implementation_not_available");
    AXT_END();
    return 0;
}
#else
#include <stdarg.h>
#include <stdlib.h>
#include <setjmp.h>
#include <ax/cpu.h>
#include <ax/irq.h>
#include <ax/irq_ext.h>

/* Hardware/kernel hooks the implementation calls. */
static int eoi_count;
/* ioapic stubs (real ioapic.c needs hardware) */
static int io_route_rc, io_unmask_rc, io_masks, io_routes __attribute__((unused)); static uint32_t io_last_gsi;
uint32_t ax_ioapic_isa_to_gsi(uint8_t isa) { return isa == 0 ? 2 : isa; }
int ax_ioapic_route(uint32_t gsi, uint8_t vec, uint32_t fl) { (void)vec; (void)fl; io_last_gsi = gsi; io_routes++; return io_route_rc; }
int ax_ioapic_unmask(uint32_t gsi) { (void)gsi; return io_unmask_rc; }
int ax_ioapic_mask(uint32_t gsi) { (void)gsi; io_masks++; return 0; }
/* W14's irq.h declares void ax_irq_free_isa; W10's irq.c returns int. Call it as int. */
static int isa_hits; static void *isa_ctx;
static void isa_h(void *c) { isa_hits++; isa_ctx = c; }
void ax_irq_eoi(void) { eoi_count++; }
static jmp_buf panic_jb;
static int panicked;
void ax_panic(const char *fmt, ...) { (void)fmt; panicked = 1; longjmp(panic_jb, 1); }

static int calls_a, calls_b __attribute__((unused)); static void *last_arg; static int order[8], norder;
static void ha(struct ax_regs *r, void *arg) { (void)r; calls_a++; last_arg = arg; order[norder++] = 1; }
static void hb(struct ax_regs *r, void *arg) { (void)r; calls_b++; (void)arg; order[norder++] = 2; }

static struct ax_regs *last_ret; static struct ax_regs *last_in;
static struct ax_regs other_frame; static int frame_calls, eoi_at_frame_call; static struct ax_regs *frame_ret;
static struct ax_regs *fh(struct ax_regs *r, void *arg) { (void)r; (void)arg; frame_calls++; eoi_at_frame_call = eoi_count; return frame_ret; }
static void disp(unsigned v) { static struct ax_regs r; r = (struct ax_regs){ .vector = v }; last_in = &r; last_ret = ax_irq_dispatch(&r); }

int run_irq(void)
{
    int tag1, tag2;
    AXT_BEGIN("host_irq");
    ax_irq_init();
    AXT_EQ("init_reserves_0xff_register_fails", ax_irq_register(0xFF, ha, 0), -1);
    AXT_EQ("init_0xff_still_reserved_before_owner", ax_irq_register(0xFF, hb, 0), -1);

    /* range checks (vector arg is uint8_t, so only 0..31 can be rejected) */
    AXT_EQ("reg_vec0_einval", ax_irq_register(0, ha, 0), -1);
    AXT_EQ("reg_vec31_einval", ax_irq_register(31, ha, 0), -1);
    AXT_EQ("reg_null_fn_einval", ax_irq_register(0x40, 0, 0), -1);
    AXT_EQ("reg_vec32_ok", ax_irq_register(32, ha, &tag1), 0);
    AXT_EQ("reg_vec254_ok", ax_irq_register(254, ha, &tag1), 0);

    /* exclusive policy */
    AXT_EQ("excl_reg_ok", ax_irq_register(0x50, ha, &tag1), 0);
    AXT_EQ("excl_second_ebusy", ax_irq_register(0x50, hb, 0), -1);
    AXT_EQ("excl_blocks_shared", ax_irq_register_shared(0x50, hb, 0), -1);
    AXT_EQ("excl_dup_ebusy", ax_irq_register(0x50, ha, &tag1), -1);

    /* dispatch calls the handler with its arg, counts, sends EOI */
    calls_a = 0; eoi_count = 0; last_arg = 0;
    disp(0x50);
    AXT_CHECK("dispatch_calls_fn", calls_a == 1);
    AXT_CHECK("dispatch_passes_arg", last_arg == &tag1);
    AXT_EQ("dispatch_sends_eoi", eoi_count, 1);
    AXT_EQ("dispatch_counts", ax_irq_count(0x50), 1);
    AXT_EQ("dispatch_not_unhandled", ax_irq_unhandled(0x50), 0);

    /* unhandled vector */
    eoi_count = 0;
    disp(0x51); disp(0x51);
    AXT_EQ("unhandled_counted", ax_irq_unhandled(0x51), 2);
    AXT_EQ("unhandled_still_eoi", eoi_count, 2);

    /* unregister */
    AXT_EQ("unreg_wrong_arg_enoent", ax_irq_unregister(0x50, ha, 0), -1);
    AXT_EQ("unreg_ok", ax_irq_unregister(0x50, ha, &tag1), 0);
    AXT_EQ("unreg_twice_enoent", ax_irq_unregister(0x50, ha, &tag1), -1);
    AXT_EQ("unreg_vec_lt32_einval", ax_irq_unregister(5, ha, 0), -1);
    AXT_EQ("reg_after_unreg_ok", ax_irq_register(0x50, hb, 0), 0);

    /* shared chains, in registration order */
    AXT_EQ("shared_first", ax_irq_register_shared(0x60, ha, &tag1), 0);
    AXT_EQ("shared_second", ax_irq_register_shared(0x60, hb, &tag2), 0);
    AXT_EQ("shared_dup_ebusy", ax_irq_register_shared(0x60, ha, &tag1), -1);
    AXT_EQ("shared_same_fn_diff_arg_ok", ax_irq_register_shared(0x60, ha, &tag2), 0);
    AXT_EQ("shared_blocks_exclusive", ax_irq_register(0x60, hb, 0), -1);
    norder = 0; eoi_count = 0;
    disp(0x60);
    AXT_CHECK("shared_all_run_in_order", norder == 3 && order[0] == 1 && order[1] == 2 && order[2] == 1);
    AXT_EQ("shared_single_eoi", eoi_count, 1);
    AXT_EQ("shared_unreg_middle", ax_irq_unregister(0x60, hb, &tag2), 0);
    norder = 0; disp(0x60);
    AXT_CHECK("shared_after_unreg_two_run", norder == 2);
    ax_irq_unregister(0x60, ha, &tag1); ax_irq_unregister(0x60, ha, &tag2);
    AXT_EQ("shared_empty_becomes_free_exclusive_ok", ax_irq_register(0x60, hb, 0), 0);

    /* reserve */
    AXT_EQ("reserve_free_ok", ax_irq_reserve(0xF0), 0);
    AXT_EQ("reserve_idempotent", ax_irq_reserve(0xF0), 0);
    AXT_EQ("reserve_in_use_ebusy", ax_irq_reserve(0x60), -1);
    AXT_EQ("reserve_vec_lt32_einval", ax_irq_reserve(3), -1);
    AXT_EQ("register_reserved_ebusy", ax_irq_register(0xF0, ha, 0), -1);
    AXT_EQ("register_shared_reserved_ebusy", ax_irq_register_shared(0xF0, ha, 0), -1);
    /* policy (current irq.c): reserve alone does not suppress EOI; only a noeoi owner does */
    eoi_count = 0; disp(0xF0);
    AXT_EQ("reserved_unowned_dispatch_still_eoi", eoi_count, 1);
    calls_a = 0;
    AXT_EQ("noeoi_on_reserved_ok", ax_irq_register_noeoi(0xF0, ha, 0), 0);
    eoi_count = 0; disp(0xF0);
    AXT_EQ("noeoi_dispatch_no_eoi", eoi_count, 0);
    AXT_EQ("noeoi_dispatch_calls_fn", calls_a, 1);

    /* reservation must survive its owner unregistering (else the allocator hands the vector out) */
    AXT_EQ("reserve_f1", ax_irq_reserve(0xF1), 0);
    AXT_EQ("noeoi_owner_f1", ax_irq_register_noeoi(0xF1, ha, 0), 0);
    AXT_EQ("noeoi_owner_f1_unreg", ax_irq_unregister(0xF1, ha, 0), 0);
    AXT_EQ("reservation_survives_unregister", ax_irq_register(0xF1, hb, 0), -1);
    /* a FAILED reserve (vector in use) must not mark it reserved: after its handler leaves it is free again */
    AXT_EQ("reserve_in_use_fails_again", ax_irq_reserve(0x61 - 1 + 0), -1);
    AXT_EQ("excl_62", ax_irq_register(0x62, ha, 0), 0);
    AXT_EQ("reserve_in_use_62_fails", ax_irq_reserve(0x62), -1);
    AXT_EQ("unreg_62", ax_irq_unregister(0x62, ha, 0), 0);
    AXT_EQ("failed_reserve_leaves_vector_registrable", ax_irq_register(0x62, hb, 0), 0);

    /* alloc */
    int seen[256] = {0}, n = 0, bad = 0, first = -1, last = -1, v;
    while ((v = ax_irq_alloc_vector()) >= 0) {
        if (v < 0x30 || v > 255 || seen[v]) bad++;
        if (first < 0) first = v;
        last = v; seen[v] = 1; n++;
    }
    AXT_EQ("alloc_returns_enospc_when_full", v, -1);
    AXT_EQ("alloc_no_dup_or_out_of_range", bad, 0);
    AXT_EQ("alloc_first_is_lowest_free", first, 0x30);
    AXT_CHECK("alloc_skips_used_and_reserved", !seen[0x50] && !seen[0x60] && !seen[0x62] && !seen[0xF0] && !seen[0xF1] && !seen[254] && !seen[255]);
    AXT_CHECK("alloc_count_expected", n == (255 - 0x30 + 1) - 7); /* 0x50,0x60,0x62,0xF0,0xF1,0xFE,0xFF taken */
    (void)last;
    AXT_EQ("alloc_register_on_allocated_ok", ax_irq_register(first, ha, 0), 0);
    AXT_EQ("free_registered_vector_ebusy", ax_irq_free_vector(first), -1);
    AXT_EQ("free_allocated_ok", ax_irq_free_vector(0x31), 0);
    AXT_EQ("free_twice_ebusy", ax_irq_free_vector(0x31), -1);
    AXT_EQ("alloc_reuses_freed", ax_irq_alloc_vector(), 0x31);
    AXT_EQ("free_lt32_einval", ax_irq_free_vector(2), -1);

    /* pool exhaustion: 512 actions total; shared chain on a fresh allocated vector */
    ax_irq_free_vector(0x31);
    {
        int rc = 0, cnt = 0;
        static char tags[1024];
        /* free the other allocated vectors' ownership isn't needed: register on 0x31 shared */
        while (cnt < 1024 && (rc = ax_irq_register_shared(0x31, ha, &tags[cnt])) == 0) cnt++;
        AXT_EQ("pool_exhaustion_enospc", rc, -1);
        AXT_CHECK("pool_size_positive_and_bounded", cnt > 0 && cnt <= 512);
        /* freeing one slot makes registration possible again */
        AXT_EQ("pool_unreg_frees_slot", ax_irq_unregister(0x31, ha, &tags[0]), 0);
        AXT_EQ("pool_reuse_after_free", ax_irq_register_shared(0x31, ha, &tags[0]), 0);
    }

    /* frame hook (scheduler tick): EOI before the hook, hook may switch frames */
    AXT_EQ("frame_reg_ok", ax_irq_register_frame(0x70, fh, 0), 0);
    AXT_EQ("frame_reg_twice_fails", ax_irq_register_frame(0x70, fh, 0), -1);
    AXT_EQ("frame_blocks_plain_register", ax_irq_register(0x70, ha, 0), -1);
    AXT_EQ("frame_reg_on_used_vector_fails", ax_irq_register_frame(0x60, fh, 0), -1);
    AXT_EQ("frame_reg_lt32_fails", ax_irq_register_frame(4, fh, 0), -1);
    AXT_EQ("frame_reg_null_fails", ax_irq_register_frame(0x71, 0, 0), -1);
    frame_ret = 0; frame_calls = 0; eoi_count = 0;
    disp(0x70);
    AXT_CHECK("frame_null_return_resumes_same_frame", last_ret == last_in);
    AXT_EQ("frame_hook_called", frame_calls, 1);
    AXT_EQ("frame_eoi_exactly_once", eoi_count, 1);
    AXT_EQ("frame_eoi_before_hook", eoi_at_frame_call, 1);
    frame_ret = &other_frame; disp(0x70);
    AXT_CHECK("frame_switch_returns_new_frame", last_ret == &other_frame);
    AXT_EQ("frame_counts", ax_irq_count(0x70), 2);
    AXT_CHECK("plain_dispatch_returns_same_frame", (disp(0x50), last_ret == last_in));

    /* ISA layer */
    {
        int isa_tag;
        AXT_EQ("isa_bad_irq_einval", ax_irq_request_isa(16, isa_h, 0), -1);
        AXT_EQ("isa_null_handler_einval", ax_irq_request_isa(4, 0, 0), -1);
        io_masks = 0; ax_irq_free_isa(4); AXT_EQ("isa_free_unused_is_noop", io_masks, 0);
        /* make room: free some vectors by releasing the shared chain on 0x31 */
        for (int i = 0; i < 600; i++) { static char x[1]; (void)x; }
        ax_irq_unregister(first, ha, 0);
        ax_irq_free_vector(first);
        io_routes = 0; io_masks = 0;
        int r = ax_irq_request_isa(4, isa_h, &isa_tag);
        AXT_EQ("isa_request_ok", r, 0);
        AXT_EQ("isa_routes_gsi_from_override_map", io_last_gsi, 4);
        AXT_EQ("isa_double_request_ebusy", ax_irq_request_isa(4, isa_h, 0), -1);
        ax_irq_free_isa(4);
        AXT_EQ("isa_request_again_after_free", ax_irq_request_isa(4, isa_h, &isa_tag), 0);
        ax_irq_free_isa(4);
        AXT_CHECK("isa_free_masks_source", io_masks >= 1);
        io_masks = 0; ax_irq_free_isa(4); AXT_EQ("isa_free_twice_is_noop", io_masks, 0);
        io_route_rc = -1;
        AXT_EQ("isa_route_failure_propagates", ax_irq_request_isa(5, isa_h, 0), -1);
        io_route_rc = 0;
        AXT_EQ("isa_slot_released_after_failure", ax_irq_request_isa(5, isa_h, 0), 0);
        ax_irq_free_isa(5);
        io_unmask_rc = -1;
        AXT_EQ("isa_unmask_failure_propagates", ax_irq_request_isa(6, isa_h, 0), -1);
        io_unmask_rc = 0;
        (void)isa_hits; (void)isa_ctx;
    }

    /* dispatch of a bad vector panics */
    panicked = 0;
    if (setjmp(panic_jb) == 0) disp(7);
    AXT_CHECK("dispatch_vec_lt32_panics", panicked == 1);
    panicked = 0;
    if (setjmp(panic_jb) == 0) disp(256);
    AXT_CHECK("dispatch_vec_gt255_panics", panicked == 1);

    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
