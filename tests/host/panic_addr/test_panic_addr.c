/* SPDX-License-Identifier: MIT */
/* Host test of kernel/arch/x86_64/panic_addr.h (hardened panic address masking). Host-tested, not QEMU-verified.
 * PA_HDR is the header path (the real one, or a mutated copy for the negative controls). */
#include "../axtest.h"
#include <string.h>
#include <stdint.h>
#ifndef PA_HDR
#error "define PA_HDR"
#endif
#include PA_HDR
struct axt_state axt;

#define KS 0xFFFFFFFF80000000ull
#define KE 0xFFFFFFFF80200000ull

static const char *r(uint64_t v, enum ax_pa_kind k, int with0x)
{
	static char b[64];

	memset(b, 'X', sizeof b);
	ax_pa_render(b, sizeof b, v, k, KS, KE, with0x);
	return b;
}
#define EQS(name, got, want) AXT_CHECK(name, strcmp((got), (want)) == 0)

int main(void)
{
	char s[8];

	AXT_BEGIN("host_panic_addr");
	/* inside the image: offset form, no leading zeros */
	EQS("image_start", r(KS, AX_PA_VALUE, 0), "kimg+0x0");
	EQS("image_rip", r(KS + 0x2910, AX_PA_VALUE, 0), "kimg+0x2910");
	EQS("image_last_byte", r(KE - 1, AX_PA_VALUE, 0), "kimg+0x1fffff");
	EQS("image_with0x_same", r(KS + 0x1abcd, AX_PA_VALUE, 1), "kimg+0x1abcd");
	/* just below / at the end of the image: kernel half but not image */
	EQS("image_end_is_kaddr", r(KE, AX_PA_VALUE, 0), "<kaddr>");
	EQS("below_image_kernel_half", r(KS - 1, AX_PA_VALUE, 0), "<kaddr>");
	/* kernel half: HHDM, stacks, MMIO, top of address space */
	EQS("hhdm_base", r(0xFFFF800000000000ull, AX_PA_VALUE, 0), "<kaddr>");
	EQS("kstack_arena", r(0xFFFFC90000001000ull, AX_PA_VALUE, 0), "<kaddr>");
	EQS("all_ones", r(~0ull, AX_PA_VALUE, 1), "<kaddr>");
	/* canonical hole boundary: below the kernel half is NOT masked (not a kernel address) */
	EQS("hole_top_raw", r(0xFFFF7FFFFFFFFFFFull, AX_PA_VALUE, 0), "ffff7fffffffffff");
	EQS("user_raw", r(0x401000, AX_PA_VALUE, 0), "0000000000401000");
	EQS("user_raw_0x", r(0x401000, AX_PA_VALUE, 1), "0x0000000000401000");
	EQS("zero_raw", r(0, AX_PA_VALUE, 0), "0000000000000000");
	EQS("small_int_raw", r(0x206, AX_PA_VALUE, 0), "0000000000000206");
	EQS("user_top_raw", r(0x00007FFFFFFFF000ull, AX_PA_VALUE, 0), "00007ffffffff000");
	/* physical: always masked, even if the number looks like an image address or zero */
	EQS("phys_plain", r(0x9fdb000, AX_PA_PHYS, 0), "<phys>");
	EQS("phys_zero", r(0, AX_PA_PHYS, 0), "<phys>");
	EQS("phys_image_like", r(KS + 8, AX_PA_PHYS, 1), "<phys>");
	/* no leak: a masked output never contains the digits of the secret value */
	AXT_CHECK("masked_output_has_no_hex_of_value", strstr(r(0xFFFFC90000ABC000ull, AX_PA_VALUE, 0), "abc") == NULL);
	/* buffer handling */
	memset(s, 'X', sizeof s);
	ax_pa_render(s, 4, KS + 1, AX_PA_VALUE, KS, KE, 0);
	EQS("truncate_cap4", s, "kim");
	AXT_CHECK("truncate_no_overrun", s[4] == 'X');
	memset(s, 'X', sizeof s);
	ax_pa_render(s, 0, KS, AX_PA_VALUE, KS, KE, 0);
	AXT_CHECK("cap0_writes_nothing", s[0] == 'X');
	ax_pa_render(s, 1, KS, AX_PA_VALUE, KS, KE, 0);
	AXT_CHECK("cap1_empty_string", s[0] == 0);
	AXT_END();
	return axt.fail ? 1 : 0;
}
