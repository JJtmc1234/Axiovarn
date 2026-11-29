<!-- SPDX-License-Identifier: MIT -->
# klog clock wiring (T011 follow-up, proposal)

Author: L14-W01. Status: **proposal; nothing here is applied to kernel code on this branch.** L06 has no objection to P1 (prepared separately on `agent/L14-W01-p1`). L04 accepted P2 and its W09 owns it (section 3).
Base: main d860b5c4. Design context: `docs/klog-design.md`.

## 0. Summary

- On main `klog_set_clock` is never called in a normal build, so every `ts` is 0.
- `ax_clock_init()` is **not called in the default kernel either** (`AX_ARCH_ENABLE_INTERRUPTS` defaults to 0, and the only calls are in `arch_irq_init` and `ax_timer_init`, both behind it). So in the default kernel there is no calibrated clock to wire.
- Recommendation: klog uses `ax_refclk_ns` from `klog_init()` on, through a 10 line change in `kernel/log/klog.c` (my file). No change in `main.c`, `printk.c` or `panic.c`. `ts` then is a **monotonic ordering stamp, not wall time** (table in section 1).
- One L04 change is needed before `ts` can be trusted in an interrupts-enabled build: `ax_clock_init()` is documented as idempotent but is not, and the second call (from `ax_timer_init`) rewinds the clock. One line fix in section 3.
- Passing `ax_refclk_ns` straight to `klog_set_clock` does not compile (type mismatch, section 3). A wrapper is required.

Evidence is QEMU runs in a scratch tree (section 4), judged by `tests/klog/check_ts.py`.

## 1. Where the call goes and what `ts` means

`ax_refclk_ns()` (kernel/arch/x86_64/tsc.c) has three states:

| State | Value returned |
|---|---|
| `tsc_freq == 0` (before `ax_clock_init`, or it failed, or no TSC source) | synthetic: `soft_ns += 1000` on **every call**, returns `soft_ns`. Delays add their length. Not real time. |
| calibrated | `ns_offset + cycles_to_ns(rdtsc - tsc_base)`. `ns_offset` is `soft_ns` at the moment of calibration, so the value never jumps at the first calibration. |
| host/other arch | symbol absent, see below |

Hence what a reader may assume about `ts`:

| Build / moment | `ts` is | Safe to read as |
|---|---|---|
| default kernel (interrupts off): all records | `1000 * (number of ax_refclk_ns calls so far)`. In the run in section 4 every record was exactly `seq * 1000`, because klog is the only caller. | order only. Differences are meaningless. |
| interrupts build, before `ax_clock_init` | same synthetic counter | order only |
| interrupts build, after a successful `ax_clock_init` | synthetic offset + TSC nanoseconds since calibration | elapsed time between two records after that point, to TSC accuracy. Still **not** time since boot: the calibration sampling windows (3 samples of 20 ms per set, see tsc.c) are not counted, and the pre-calibration part is 1 us per call. |
| `ax_clock_init` failed | `arch_init` panics ("TSC calibration failed"); `ts` stays synthetic | order only |
| other arch (aarch64 proof kernel) | 0, as today (weak symbol absent) | nothing |

Further caveats that go in the field description:

- The epoch is arbitrary. It is not Unix time and not the RTC. For wall time use `ax_time_*` (L04-W11) when it is up.
- A non-invariant TSC (QEMU printed `invariant=0` in the run below) may change rate; `ts` is then approximate.
- `ts` can be equal for consecutive records after calibration (resolution of the TSC conversion); it must never decrease.
- seq is the ordering truth. If `ts` and `seq` ever disagree, trust `seq`.

Why not `ax_time_ns`? It returns 0 until `ax_timer_init`, so early records would keep `ts` 0 and the default kernel would never get one. It does have an atomic monotonic clamp (`last_ns`), so it is the better source once the default boot calls `ax_timer_init`; switching is a one word change in `boot_clock()` below.

Why not call `ax_clock_init` ourselves from klog or `kmain`? It spends at least 60 ms in PIT or HPET sampling windows (3 samples of 20 ms in tsc.c, one retry possible) and it is L04's boot decision. Not proposed here.

## 2. Context: IRQ, panic, re-entrancy, SMP

Callers of the clock inside klog (kernel/log/klog.c):

- `klog_vwrite` and the printk tee call `now()` only **after** `lock_try` succeeded, i.e. with IRQs disabled on this CPU and klog's flag held. An IRQ handler that logs while the main line holds the lock loses its record and never reaches the clock. So the clock is never entered twice by klog on one CPU.
- `klog_panic` is deliberately lock-free and may interrupt anything, including code inside `ax_refclk_ns`.

Requirements on any function given to `klog_set_clock`:

1. No locks, no blocking, no allocation, no logging (a log call inside the clock would re-enter klog from under its own lock).
2. Callable with IRQs off, from IRQ context and from the panic path.
3. Bounded and monotonic.

`ax_refclk_ns` meets 1 and 2 by reading: it takes no lock and has no `ax_log`. Monotonic: yes, apart from the double `ax_clock_init` below.

Risks, all from reading `tsc.c`, not provoked:

- **Double `ax_clock_init` (observed, section 4).** `ax_clock_init` always re-runs and sets `ns_offset = soft_ns` and `tsc_base = rdtsc`. With `AX_ARCH_ENABLE_INTERRUPTS=1` it runs twice (`arch_irq_init`, then `ax_timer_init`). Real time restarts from the old synthetic value, so `ts` goes backwards (QEMU: 9539 then 9459) and the first calibration's time is lost. The header says "Idempotent"; the code is not. Fix P2.
- **Torn update window.** In `ax_clock_init`, `tsc_freq` is stored a few instructions before `ns_offset`/`tsc_base`. A panic or NMI landing in that window would compute `rdtsc - old tsc_base` and print a huge `ts` once. IF is 0 there in the current order, so only NMI/MCE or a panic could hit it. L04's P2 stores `tsc_freq` last; once it has landed, a read from NMI or panic context sees either the synthetic state or a fully set up calibrated state, so such reads are safe.
- **SMP (the tsc.c comment: "Not SMP-safe (BSP boot code only)").** Applies to the synthetic path: `soft_ns += 1000` is a plain read-modify-write, so two CPUs can lose an update and produce duplicate or even backward `ts`. klog's own lock serialises klog's callers, but other callers of `ax_refclk_ns` and `ax_refclk_delay_us` (poll loops, delays) do not take it. Rule from L04's `docs/smp-bringup.md` (as relayed by L04): `ax_clock_init` must have succeeded before any AP runs code that calls `ax_log`, `ax_refclk_ns` or `ax_clock_us`, or `soft_ns` must become an `__atomic` add (P2 does this). The calibrated path only reads shared state and is fine across CPUs **provided the TSCs are synchronised across CPUs, and nothing in the tree checks that**. Until a TSC sync check exists, `ts` from different CPUs may be skewed even when each CPU's stream is fine. Not an issue while only the BSP runs.
- **Side effect:** each stored record advances the synthetic clock by 1 us, which also moves the timeouts of any `ax_clock_us()` based wait that runs before calibration. Each log call is one extra tick in such a wait; negligible, but it is a coupling.

## 3. Patch sketch (NOT applied; diffs are against main d860b5c4)

### P1, `kernel/log/klog.c` (klog, my file)

`klog_set_clock` takes `u64 (*)(void)` and `ax_refclk_ns` returns `uint64_t`; in the kernel those are `unsigned long long` and `unsigned long`. Passing `ax_refclk_ns` directly fails to build (`-Wincompatible-function-pointer-types`, which is an error here), so a wrapper is needed. The reference is weak so that arches without the symbol still link (ts stays 0) and the host tests, built with `KLOG_HOST`, do not need it.

```diff
--- a/kernel/log/klog.c
+++ b/kernel/log/klog.c
@@
 #ifdef AX_KLOG_TS_TEST
 #include <ax/refclk.h>   /* ax_refclk_ns, ax_clock_init, ax_tsc_source */
 #endif
+#ifndef KLOG_HOST
+#include <ax/refclk.h>
+/* Weak: arch/x86_64/tsc.c provides it, other arches do not (ts then stays 0). */
+extern uint64_t ax_refclk_ns(void) __attribute__((weak));
+static u64 boot_clock(void) { return ax_refclk_ns(); }   /* u64 and uint64_t differ in the kernel */
+#endif
@@ void klog_init(void)
 	ax_log_set_sink(tee_sink);
+#ifndef KLOG_HOST
+	if (ax_refclk_ns)
+		clock_ns = boot_clock;   /* synthetic counter until ax_clock_init, TSC ns after */
+#endif
 #ifdef AX_KLOG_TS_TEST
```

The comment on `klog_set_clock` in `klog.h` ("Until then ts is 0") should become: "Default on x86_64: ax_refclk_ns, a monotonic ordering stamp, see docs/klog-clock-wiring.md."

If L06 prefers an explicit call in `kmain` instead of the default inside `klog_init`, the same wrapper can be exported as `klog_use_refclk()` and called right after `klog_init()`. Either way it runs after `klog_init` and does not need `ax_clock_init` to have run.

### P2, `kernel/arch/x86_64/tsc.c` (L04, owner: L04-W09): make `ax_clock_init` idempotent as documented

L04 accepted this. W09 lands it, and L04's version is the authority; the sketch below is only the minimal form I tested.

```diff
 int ax_clock_init(void)
 {
+	if (tsc_freq)
+		return 0;   /* already calibrated: a second call must not restart ns_offset/tsc_base */
 	uint32_t a, b, c, d, maxleaf;
```

L04's version is `agent/L04-W09-clock-idem` 90fa561d (2 commits on main 4ece4424). It also (a) stores `tsc_freq` last, closing the torn window of section 2, (b) makes `soft_ns` an atomic add, and (c) adds a host test (call twice, ns does not decrease). A failed first call leaves `tsc_freq == 0`, so a retry still runs. Runs A to D below used my one-line sketch on main d860b5c4; the reproduction on L04's real commit is the second table.

### What changes for the existing test hook

`AX_KLOG_TS_TEST` (klog.c, W04) installs the same clock under a define and calls `ax_clock_init()` near the end of `klog_dump_json`. With P1 the `klog_set_clock` part is redundant; the explicit `ax_clock_init` still tests the synthetic to calibrated transition and stays useful. No change required.

## 4. QEMU test plan and what was actually run

Check script: `tests/klog/check_ts.py LOG [--min-records N]` (MIT). Reads a serial capture, never starts QEMU. Fails unless: all JSON lines parse; at least N records (default 5); every `ts > 0`; `ts` never decreases in seq order; last `ts` > first `ts`. It deliberately checks no magnitude, since `ts` is synthetic early on.
Self test on synthetic logs: `sh tests/klog/test_check_ts.sh`. It includes the required negative control (ts all 0 must FAIL), plus leading zero, decrease, constant, too few records, no records, bad JSON. Host only: 13 of 13 passed.

QEMU procedure (scratch dir under `~/.cache/axiovarn/<id>/`, `-display none`, ISO only):

```sh
make defconfig
make test-iso TEST_BUILD=$S/b TEST_CFLAGS="-DAX_BOOT_TEST=1 -DCONFIG_KLOG_DEBUG=1" J=8
timeout -s TERM 90 scripts/run-qemu.sh --iso $S/b/axiovarn.iso --display none --serial-file $S/b.serial
python3 -I tests/klog/check_ts.py $S/b.serial
```

`CONFIG_KLOG_DEBUG` is the minimum non-default flag: without it the kernel never prints JSONL, so there is nothing to judge. `AX_BOOT_TEST` only makes QEMU exit with a status (33 = pass). Otherwise this is the default kernel.

Runs I did (QEMU, TCG or KVM as chosen by `scripts/run-qemu.sh`, scratch worktree of main d860b5c4, then the diffs above applied):

| Run | Kernel | QEMU exit | check_ts.py | Facts |
|---|---|---|---|---|
| A | main, unmodified | 33 | **FAIL** (nonzero, advances) | 51 records, all `ts` 0. This is the negative control on a real boot. |
| B | + P1 | 33 | PASS | 51 records, every `ts == seq * 1000`: synthetic. |
| C | + P1, `-DAX_ARCH_ENABLE_INTERRUPTS=1` | 33 | **FAIL** (monotone) | `ts decreases after seq 8: 9539 -> 9459`. Two `tsc:` lines logged (4200637657 Hz, then 4201082869 Hz), i.e. `ax_clock_init` ran twice. |
| D | + P1 + P2 (my one-line sketch), interrupts on | 33 | PASS | 55 records, one `tsc:` line, `ts` 1000 up to 104798272 with no decrease. |

Reproduced on the real stack (QEMU, headless, same flags as above, `-DAX_BOOT_TEST=1 -DCONFIG_KLOG_DEBUG=1`). Stack = scratch commit 26594e70 = main 4ece4424 + L04's `agent/L04-W09-clock-idem` 90fa561d + this P1 cherry-picked. Measured on that hash, not on the branch tip of this doc:

| Run | Kernel | QEMU exit | check_ts.py | Facts |
|---|---|---|---|---|
| B | stack, default flags | 33 | PASS | 51 records, every `ts == seq * 1000`, 0 `tsc:` lines (no calibration in the default kernel). |
| C' / D | stack, `-DAX_ARCH_ENABLE_INTERRUPTS=1` | 33 | PASS | 55 records, 1 `tsc:` line, `ts` 1000 up to 110083626, no decrease. C' and D are the same configuration. |
| negative control | main 4ece4424 + P1 **without** P2, interrupts on | 33 | **FAIL** (monotone) | 56 records, 2 `tsc:` lines, `ts decreases after seq 8: 10489 -> 9869`. The P2 dependency is real. |

`make defconfig && make test` on the stack: rc 0, 4 of 4 pass (boot-smoke, kernel-smoke-bios, kernel-smoke-uefi, kernel-smp).

Not run or not proven:

- Only the BSP, no SMP, no real hardware. The SMP and NMI-window risks in section 2 are from reading the code.
- `ts` accuracy against a real clock was not measured; the check proves ordering and presence only.
- The panic path was not re-run in QEMU with the clock wired (the existing `tests/klog/qemu_followup.sh` covers the panic dump without P1).
- The full boot test suite and the aarch64 proof build were not run with P1. The weak reference is meant to keep aarch64 linking (symbol absent gives `ts` 0), which I did not build.
- Host tests (`tests/klog/run*.sh`) were not re-run for P1; it is under `#ifndef KLOG_HOST`.

Suggested acceptance once P1 and P2 land: runs B and D must pass, and A (before P1) and C (before P2) are the documented reds, so keep them out of CI as expected failures or run them only with the patch removed.

## 5. Open items

- L06: no objection to P1. Choice between the default inside `klog_init` (what is prepared) and an explicit `klog_use_refclk()` call in `kmain` is theirs; the default needs no change in their files.
- L04: P2 accepted, owned by W09 (90fa561d). Run D reproduced on it, see section 4. Do not merge P1 without P2 in interrupts-enabled builds.
- Whoever starts the APs: the `ax_clock_init` before AP rule in section 2, and a TSC sync check if `ts` is to be comparable across CPUs.
- If the default boot ever calls `ax_clock_init`/`ax_timer_init`, `ts` becomes real time in the default kernel with no klog change.
