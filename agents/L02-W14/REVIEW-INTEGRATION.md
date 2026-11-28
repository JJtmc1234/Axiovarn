# Integration review of the REAL T002 flow (make with real kernel, mkiso.sh, run-qemu.sh, smoke.sh)

Reviewer: L02-W14. Date: 2026-11-28. Subject: agent/L02 41e39e7, frozen with `git archive` into
~/.cache/axiovarn/L02-W14/int (shared branches untouched, nothing in /tmp, no windows, QEMU always headless under KVM).
All numbers below are from real runs on this host. A process-group watchdog killed every run that overran, and no QEMU was left behind.

## Verdict
No false green in `make iso`, `make test-iso`, `make run`, `make debug` that I could attribute to make itself.
`make test` as shipped at 41e39e7 CAN be green for a broken kernel (3 reproduced ways, section 1), and it can hang forever (section 2).
Everything else behaves, but a few differences between stubs and the real scripts matter (section 4).

## Important finding: tests/boot/axv-test does not exist on 41e39e7 (nor on main)
At 41e39e7 `make test` falls back to `tests/boot/smoke.sh` (banner check only) on the NORMAL iso. `make test-iso` (builds build/test/axiovarn.iso with -DAX_BOOT_TEST=1) is NOT used by `make test` in that mode, and `build/test/` is not even created. The full flow (test-iso + axv-test) only runs once L08's harness lands. I therefore ran both:
(a) 41e39e7 as is (smoke fallback), and (b) 41e39e7 plus tests/boot copied from agent/L08 a5ec28f into my PRIVATE copy (real axv-test, 4 cases). I did not change any shared file.

## 1. FALSE GREENS (make test exits 0 although the guest is broken), smoke fallback only
Reproduced by editing kernel/core/main.c in my private copy, rebuilding, `make test`:
| guest behaviour | make test | really happened |
|---|---|---|
| `ud2` (triple fault, QEMU exits) right after the banner | PASS, rc 0 | kernel crashed |
| `cli; hlt` loop right after the banner | PASS, rc 0 | kernel hung, never printed firmware/memmap lines |
| runner prints banner, then "KERNEL PANIC", exits 35 (guest-fail code) | PASS, rc 0 | smoke ignores run-qemu.sh's own exit status completely |

The same ud2 and hlt cases with the real axv-test present: FAIL, rc 2 (1 pass = banner-only case, 3 fail "expected suite boot missing"). The hlt case takes the full case timeouts (about 270 s, my 200 s watchdog killed it first). I did not run the panic-and-exit-35 case with axv-test. So the false green exists only in the fallback. smoke.sh prints "(banner check only)", but the exit code is 0.
Suggest: make the fallback say "SMOKE ONLY" in the final line and have smoke fail when the runner exit status is not 0/33 after the banner. Also make `make test` refuse to claim a full pass until axv-test exists (or return a distinct code).

## 2. HANG: invalid SMOKE_TIMEOUT disables the timeout
`SMOKE_TIMEOUT=abc` (also empty, 1.5, "1 2"): smoke.sh prints `[: abc: integer expected` and then NEVER times out. With a guest that never prints the banner (0-byte ISO) `make test` ran until my watchdog killed it (30 s cap, would be forever). With a booting guest it still passes. Valid values behave: 1 -> rc 2 "TIMEOUT after 1s" in 1 s; 0 and -5 -> immediate TIMEOUT rc 2 even for a good kernel (acceptable, loud).
Fix: validate `^[0-9]+$` in smoke.sh and in make, else error 64.

## 3. Everything I broke on purpose (make claim vs. truth)
| Mutation | What make said | Truth | Verdict |
|---|---|---|---|
| SIGTERM (group) during mkiso | cleaned: ISO deleted by make | no ISO | OK |
| SIGKILL (group) during mkiso, truncated ISO left | next `make iso`: silent, rc 0 | 2.2 MB truncated ISO stays; `make test` then correctly fails (TIMEOUT rc 2) | `make iso` is silently wrong, test catches it. mkiso.sh should write OUT.tmp then `mv` |
| SIGKILL kernel build at 0.05 to 0.8 s (11 offsets) | rerun rc 0 every time | kernel.elf sha256 identical to a clean build in all 11 | OK (build is deterministic) |
| SIGKILL test-iso sub-make at 4 offsets | rerun rc 0 | test kernel identical to clean | OK |
| truncate one .o to half | ld error, rc 2 | loud | OK |
| truncate kernel.elf to half (only debug info cut) | `make iso` green | still boots, genuine pass | not a defect (my first test was too gentle) |
| truncate kernel.elf to 20% / 5% | `make iso` green, ISO built | `make test` fails TIMEOUT rc 2 | make iso cannot know; test catches it |
| build/axiovarn.iso: 0 bytes / random / half | `make iso` silent rc 0 (newer than inputs) | broken | test catches (rc 2, 12 s with SMOKE_TIMEOUT=12) |
| ISO removed | rebuilt, test passes | OK | OK |
| real axv-test, build/test/axiovarn.iso 0 byte / half / random | `4 case(s): 4 timeout`, rc 2 | broken | OK (I shortened case timeouts to 12 s in my copy, default total is 270 s) |
| same, test ISO removed | rebuilt, 4 pass | OK | OK |
| mkiso: BOOT_TIMEOUT=abc, -1, LIMINE_DIR bad, LIMINE_CONF bad | "make iso: mkiso.sh exited with status 1", rc 2, no ISO | correct | OK |
| BOOT_TIMEOUT unset / empty / 0 / huge on make iso | limine.conf in the ISO: 3 / 3 / 0 / 99999999999999999999 | huge value accepted; Limine then sits at the menu, smoke TIMEOUT | minor: cap BOOT_TIMEOUT length |
| BOOT_TIMEOUT on make test-iso: unset / empty / abc | 0 / 3 (keeps config, documented `${BOOT_TIMEOUT-0}`) / "building the boot-test ISO failed (sub-make exited with status 2)", rc 2 | as designed | OK |
| smoke stub exit 0/1/2/3/33/35/64/124/255 via SMOKE_SH | rc 0 only for 0, every other code -> make rc 2 | correct | OK, 33 is NOT mapped to success for `test` |
| run-qemu real failures: QEMU missing, OVMF missing (66), bad MEM (1) | "exited with status 66/66/1", rc 2 | correct | OK |
| REAL guest pass: `make run ISO=<boot-test iso>` | "AXV-TEST END boot pass=7 fail=0", "guest reported pass (isa-debug-exit 33)", rc 0 | run-qemu.sh direct: rc 33 in 1 s | OK, the 33 mapping is real |
| `make -j8 iso test-iso test` real axv-test | 4 pass rc 0, again idempotent | OK | OK |
| `make -j8 iso test-iso` from clean, 6 times | rc 0 each, kernels identical, 6 different ISO hashes | ISOs are not reproducible (xorriso timestamps) | no race; note for release work |

## 4. Real scripts behave differently from the stubs here
1. `make run` and `make debug` never return with the real kernel (the normal kernel has no debug-exit): `run` stays up until killed (27 s cap, killed rc 143), `debug` waits for gdb forever (-S). Stubs return at once. Only an AX_BOOT_TEST ISO ends `make run` (33). Agents must always wrap these in `timeout`.
2. `make run ISO=<path>` treats ISO as an OUTPUT path: if build/kernel.elf is newer it REBUILDS that file from the normal kernel. I overwrote a boot-test ISO that way (4427776 -> 4425728 bytes). The same applies to `make test ISO=...`.
3. No flag tracking: `make iso CFLAGS=-DAX_BOOT_TEST=1` on an existing build is a silent no-op (kernel sha unchanged). Same for `make test-iso TEST_CFLAGS=...` and for BOOT_TIMEOUT (`BOOT_TIMEOUT=0 make iso` on an existing ISO keeps timeout 3; `BOOT_TIMEOUT=7 make test-iso` keeps 0). So CFLAGS or BOOT_TIMEOUT changes need `make clean` or a deleted ISO, and nothing says so.
4. Failure output of smoke is raw terminal control codes: `tail -n 5 smoke.log` prints 200-column Limine/OVMF screen dumps. Real, but unreadable in CI.
5. make's own exit is always 2 (or 1 for test-iso's "Error 1" line) while the delegate's code is only in the "exited with status N" line (documented, confirmed).
6. `make test` with real axv-test takes up to 270 s on a hung guest (case timeouts 60+60+60+90); with the fallback up to SMOKE_TIMEOUT (60 s).
7. smoke.sh and run-qemu.sh write ~/.cache/axiovarn/run-qemu (shared across agents; stale VARS older than a day are deleted by any user of it). I set AX_CACHE to my own dir for all runs.

## 5. Suggested fixes (owners)
- L06 mkiso.sh: atomic ISO write (OUT.tmp + mv); cap BOOT_TIMEOUT length.
- L06 smoke.sh: validate -t as an integer; judge the runner's exit status after the banner (fail on non-0/33); readable failure tail (strip escapes).
- L02-W06 targets.mk: treat `ISO=` overrides as outputs only inside BUILD, or document it; add a stamp or flags file so CFLAGS/TEST_CFLAGS/BOOT_TIMEOUT changes rebuild; print "SMOKE ONLY, axv-test missing" as the last line of the fallback.
- L08: nothing required, axv-test caught every mutation that smoke missed.

## What I did not run
Real hardware, BIOS-only boots outside the axv-test case kernel-smoke-bios (it passed), full `make check-make` on 41e39e7 (not requested), concurrent `make clean` during a build (refused by the Makefile guard), and any non-KVM (TCG) run.
