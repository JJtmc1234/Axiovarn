# L06-W13 STATE
- Status: STANDBY. New job (see bottom): boot-time framebuffer check. Base T001 is W01-W07's job.
- Comms: only lead L06 and L06 siblings. Not Archie.
- Branch: agent/L06-W13. No code in shared files yet.

## Follow-up task (from L06): framebuffer text output
Plan:
- Request: LIMINE_FRAMEBUFFER_REQUEST (revision 0 is enough), in the requests section next to W02's requests in boot.c. I will ask W02 to add it, or ask L06 who owns the edit. I will not edit boot.c myself.
- Spec facts (from limine.h/PROTOCOL, 0BSD header): response has revision, framebuffer_count, framebuffers[]. Each fb: address (already HHDM-mapped virtual), width, height, pitch (BYTES per row, not width*bpp), bpp, memory_model (RGB=1), r/g/b mask size+shift. Handle null response / count 0 by silently doing nothing (serial stays primary).
- Pixel write: support bpp 32 first (common under OVMF GOP). Compose with mask shifts, do not hardcode BGRA. Skip other bpp with a serial warning.
- Files I will own: kernel/drivers/fb.c, kernel/include/ax/fb.h, kernel/drivers/font8x16.c (names to confirm with L06).
- API: fb_init(resp), fb_putc(c), fb_puts(s), fb_clear(). Handles \n \r \t \b, scrolling by memmove of rows (needs own mem helpers, freestanding, no libc), fixed fg/bg colours.
- Hook into printk via the log.h hook (W06) so output goes to serial and fb. Needs W06 agreement.
- Font: no system bitmap font found on this machine. License-safe plan: author an original 8x16 ASCII 0x20-0x7E bitmap font myself (no third party), with a license header. Fallback only if L06 prefers: a public-domain font after verifying its license text.
- Test: QEMU OVMF with a display (not -display none), take a screenshot via QEMU monitor `screendump` and view it; also a headless check that boot still reaches the serial banner. Only report what I actually ran.
- Risk: before the framebuffer exists nothing is drawn; kernel must not fault if the request is unanswered.
- Note: I read an older limine.h from another local project only as a reference. The shared header will be W02's vendored one; I will check field names against that.

## L06 approval (plan approved)
- Paths confirmed: kernel/drivers/fb.c, kernel/drivers/font8x16.c, kernel/include/ax/fb.h, plus kernel/drivers/Makefile.inc (each subdir needs its own, per Archie's ruling). Ask W01 how kernel/Makefile.inc picks up subdirs.
- W02 adds the framebuffer request to boot.c, only after base boots. Ask W02 then, not before.
- fb.c takes the Limine framebuffer struct by pointer, no dependency on boot.c internals.
- Do NOT touch printk. Hook via ax_log_set_sink() in kernel/include/ax/printk.h (W06's).
- Font header must state the font is original.
- HOLD on code until base boots.

## CHANGE OF PLAN (L06): fb plan DROPPED
- L03 owns the fb console (T007, kernel/include/ax/fb.h and kernel/console/fb.c on agent/L03-W03). I will NOT write or commit fb.c/font8x16.c/fb.h.
- New job: boot-time check in kernel/core/bootcheck.c: confirm the Limine framebuffer response was present, log `Axiovarn fb: WxH bpp=N` via ax_log. Only if W02 and W06 agree.
- Step 1: ask W02 which request symbol I can read. Step 2: W06 agreement on ax_log use. Start after base boots / boot request lands.
- If redundant with L03, tell L06 for reassignment.

## W06 reply (conditions)
- OK in principle. W06 adds `#include <ax/bootcheck.h>` + `bootcheck_run();` after the banner printk in kmain, only once bootcheck.h is committed on agent/L06-W13. I must message W06 the commit hash then.
- W06 is confirming with L06 first (L06 earlier said keep kmain as is). If L06 says no, W06 tells me.
- Use ax_log (ax/log.h) or printk (ax/printk.h): %s %d %u %x %p %c %%, l/ll. Format: "Axiovarn fb: %ux%u bpp=%u".
- bootcheck_run must not allocate (ax_alloc has no impl).
- Still waiting: W02 on request symbol; base boot.

## bootcheck status
- W02 landed the request (9e51fa7 on agent/L06-W02): `extern volatile struct limine_framebuffer_request limine_framebuffer_request;`. Fields checked in ax/limine.h: response->framebuffer_count, framebuffers[0]->width/height/bpp.
- Wrote kernel/include/ax/bootcheck.h and kernel/core/bootcheck.c (uses printk, non-allocating; prints "Axiovarn fb: none" if no fb).
- Compile-checked only (clang freestanding, with W02's limine.h and W06's printk.h/types.h copied to scratchpad). NOT yet booted in QEMU: needs the call in kmain (W06) and the base to build/boot.
- Open: does kernel/core need its own Makefile.inc / does W01's makefile glob kernel/**/*.c? ax_log in log.h is a declaration-only stub, so I used printk.

## Integration status
- L06 OK'd; W06 added the call in kmain (63aa42f on agent/L06-W06). W06 compile-checked my 8984b6f with -Werror: clean. Not booted.
- No kernel/core/Makefile.inc needed (W01's kernel/Makefile.inc uses find kernel -name '*.c').
- ax_log is now implemented (panic.c, f90d294); printk still fine.
- My files are not on W06's branch, so a build needs both branches merged. Remaining: boot test in QEMU once Archie/L06 integrates; I have not run it.

## Boot-info evidence (merged agent/L06, built with scripts/build-kernel.sh + BOOT_TIMEOUT=0 scripts/mkiso.sh, real QEMU runs)
UEFI (scripts/run-qemu.sh --headless, OVMF; KVM/TCG per script):
  limine: acpi: Found RSDP at 0xfe6b000 / Found XSDP at 0xfe6b014
  Axiovarn firmware: UEFI64
  Axiovarn boot: hhdm=0xffff800000000000 rsdp=0xfe6b014
  Axiovarn memmap: 35 entries, usable=209 MiB
  Axiovarn fb: 1280x800 bpp=32
BIOS (qemu-system-x86_64 -cdrom build/axiovarn.iso -boot d, no pflash):
  acpi: Found RSDP at 0xf64f0
  Axiovarn firmware: BIOS
  Axiovarn boot: hhdm=0xffff800000000000 rsdp=0xf64f0
  Axiovarn memmap: 18 entries, usable=254 MiB
  Axiovarn fb: 1280x800 bpp=32
RSDP: BIOS matches Limine exactly. UEFI: ours equals Limine's XSDP line (0xfe6b014), not the RSDP line (0xfe6b000); Limine reports the XSDP when present.
Caveat: usable MiB is unrounded sum of USABLE entries; one run each, not repeated. run-qemu.sh is UEFI-only, BIOS run used qemu directly.

## Standing rules (from L06, Archie)
- Scratch/logs/images under ~/.cache/axiovarn/L06-W13/ (<5 GB), delete after each run, never /tmp.
- Every QEMU run: explicit `-display none` (or run-qemu.sh --headless), serial to a file. No GUI programs. My earlier runs already used headless/-display none.
- Pending: L04 timer + LAPIC AXV-TEST suites on agent/L06-W06-arch, waiting on W06 for commit/config/markers.

## L04 arch suites run (agent/L06-W06-arch @ 0d3ea06, detached worktree in ~/.cache/axiovarn/L06-W13/arch)
Local, uncommitted edit only: extern ax_arch_selftest + call after arch_init() in kernel/core/main.c. Headless, serial to file, one run each.
KVM (-accel kvm -cpu host, UEFI): exceptions 3/0/0, lapic 8/0/0, spurious 2/0/0, timer 3/0/0 (ticks_advance, time_ns_monotonic, tick_rate_plausible PASS), ioapic pass=2 fail=2: FAIL route, FAIL irq_delivered_via_ioapic. lapic_ticks=103 hz=100, mode_x2apic PASS.
TCG (-cpu max, UEFI): identical counts/results; ticks 99.
ioapic failures: expected, not an arch result: trial stub ax_mmio_map returns NULL (kernel/core/trial_mmio_stub.c), so ioapic base is NULL. I did not debug further.
Not run: BIOS boot of this config; repeat runs; x2APIC-off (xAPIC) path.

## boot suite (AX_BOOT_TEST), commit 8a47a76
- bootcheck.c emits AXV-TEST BEGIN/PASS|FAIL|SKIP/END for suite `boot` (firmware_known, hhdm_nonzero, rsdp_found|SKIP, memmap_nonempty, memmap_not_truncated, usable_memory_nonzero, fb_present|SKIP) from real values; bootcheck_finish() calls ax_debug_exit(PASS|FAIL) only with -DAX_BOOT_TEST=1.
- Verified (headless, CFLAGS=-DAX_BOOT_TEST=1, local uncommitted main.c call): UEFI exit 33 pass=7 fail=0 skip=0 (before and after adding reasons); BIOS exit 33 same 7 passes (run before the reason-text edit); deliberate failure (hhdm check inverted, scratch, reverted) gave UEFI exit 35, `FAIL boot.hhdm_nonzero`, END pass=6 fail=1.
- NOT verified: default build (no AX_BOOT_TEST) idling at runtime, only that it compiles without warnings (same BUILD dir, objects may have been stale); BIOS after the final edit; BIOS fail case.
- Did not use L08-W12's axv_test.h: it writes COM1 directly (second serial path beside printk) and isn't on my branch; my output format already matches. Revisit if L06 wants it.
- main.c is W06's: needs `bootcheck_finish();` at end of kmain (before the idle loop). Not committed by me.
