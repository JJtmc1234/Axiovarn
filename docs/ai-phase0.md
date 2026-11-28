<!-- SPDX-License-Identifier: MIT -->
# AI subsystem phase 0 (T040)

Status of this document: written first from userspace/ai/SPEC.md and aicfg.h, then updated on 2026-11-28 after running the full test suite on a scratch copy of branch agent/L13-T040 at 86fde68e (section 7). Labels were changed to VERIFIED only where a test of that behavior passed. Everything still marked SPECIFIED was not exercised by a passing test.

Evidence labels used here:
- SPECIFIED: stated in SPEC.md or aicfg.h, no passing test found for it.
- VERIFIED: a test of this behavior passed in the run of section 7. VERIFIED always means HOST-TESTED.
- HOST-TESTED: run on the build host with a scratch `--root`, never inside Axiovarn or QEMU.
- DESIGN: in docs/design/ai (T028) only, no code.
- NOT IMPLEMENTED: out of scope for phase 0.

## 1. What phase 0 is
The smallest slice of the T028 AI design: a mode toggle, a skeleton service `axai`, a control tool `aictl`, an empty model store layout, and tests showing the OS works with AI off. Userspace only, no kernel dependency, no network calls, no downloaded models, no inference, no real model files. 

## 2. Components (code present and built, VERIFIED by the build in section 7)
| Piece | Path | Owner |
|---|---|---|
| Mode API | userspace/ai/include/aicfg.h, src/aicfg.c | header L13, impl W01 |
| Service skeleton `axai` | src/axai.c | W02 |
| Control tool `aictl` | src/aictl.c | W03 |
| Model store layout | src/store.c, include/aistore.h | W04 |
| Independence tests | tests/test_independence.sh | W05 |
| Makefile and hygiene check | Makefile | W06 |

Modes are ordered disabled < assistant < integrated < autonomous. Phase 0 caps the effective mode at `integrated`; `autonomous` is not implemented.

## 3. Build and run tests
Standalone, no libraries beyond libc (VERIFIED: builds with `cc -std=c11 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -O1 -g`, no warnings):

    make -C userspace/ai clean test

Output goes to userspace/ai/build. Tests use a scratch directory under $TMPDIR and never `/`. No sudo, QEMU, network or downloads are needed.
Tests: tests/test_aicfg.c (W01), test_axai.sh (W02), test_aictl.sh (W03), test_store.sh (W04), test_independence.sh (W05), plus the Makefile hygiene check (W06).

## 4. File and path contract (mixed, see per-item notes)
Every path is under `--root DIR` (default `/`).

| Item | Path or option | Rule |
|---|---|---|
| Ceiling | DIR/etc/ai/mode | one word and newline; missing, empty or invalid means `disabled` (fail closed) |
| User layer | `--user-config F` | missing means no limit |
| Command line layer | `--cmdline-file F` | token `ai=<mode>`, `ai=off` alias for disabled, absent no limit, invalid means disabled, last token wins |
| Effective mode | DIR/ai/mode (0444) | written only by `axai` |
| Status | DIR/ai/status/mode, DIR/ai/status/state | state is `running` or `stopped` |
| PID file | DIR/ai/runtime/axai.pid | |
| Telemetry | /etc/telemetry/level | an OS setting, deliberately not under /ai or /etc/ai |

VERIFIED by aicfg, aictl and axai tests: ceiling fail closed, `ai=off` alias, invalid command line value means disabled, absent layers impose no limit, user layer lowers but cannot raise, DIR/ai/mode is 0444, cap at integrated. SPECIFIED only (no test found): the telemetry location and the status/state value set beyond running, stopped and unknown.

Effective mode = min of the set layers (command line, ceiling, user), with the ceiling always set, then capped at `integrated`.

Store layout, empty in phase 0 (VERIFIED by test_store: exact tree created, idempotent, tamper, symlink and empty-root refusal; no files created): DIR/etc/ai/{policy.d,grants} (0755); DIR/ai/{status,control,runtime,tasks,backends,cache,log} (0755); DIR/ai/models/{active,local} (0755); DIR/ai/state/{memory,audit} (0750). Per-user ~/.ai is not created.

## 5. Behavior
- VERIFIED (test_axai, test_independence): `axai` in `disabled`: writes status and exits 0. Opens no socket, creates no thread, spawns nothing, touches nothing under DIR except DIR/ai/mode and DIR/ai/status/.
- VERIFIED (test_axai): `axai` otherwise: skeleton loop re-reading layers about every second, rewrites DIR/ai/mode on change, SIGTERM or SIGINT writes `stopped` and exits 0. No inference, no network.
- VERIFIED (test_aictl) except the euid 0 success path on `/`, which was not run: `aictl set-ceiling <mode>`: writes DIR/etc/ai/mode. Lowering needs no privilege. Raising with DIR `/` needs euid 0 and `--yes`; other roots skip the check (test sandbox). `autonomous` is refused.
- VERIFIED (test_aictl; stale, junk and foreign pids are not signalled): `aictl stop`: sets the ceiling to `disabled`, sends SIGTERM (never a core-dumping signal) to the pid in axai.pid if it exists. Idempotent.
- VERIFIED: `aictl status` prints ceiling, effective and state. `aictl mode` prints the effective mode. `aictl init-store` and `check-store` create and verify the layout.
- SPECIFIED (partly exercised): exit codes: 0 ok, 1 usage, 2 bad config or refused action, 3 store check failed.

## 6. NOT implemented in phase 0 (NOT IMPLEMENTED, DESIGN only)
- `autonomous` mode and any grants (needs the capability task T030, PROPOSED).
- `ai-broker` (policy, consent prompts, privileged operations), `aid` (inference supervisor), `ai-audit` (audit log and rollback labels).
- Models: no model files, no loader, no `ax` model packages, no inference of any kind, no remote backends.
- Kernel parts: no kernel changes, no capabilities, no trusted input path or secure attention key, no file-change notification (the skeleton polls).
- Per-user data (~/.ai), per-app modes, the key chord kill switch, boot parameter handling by init, packaging (`ax remove ai`), build option.
- Anything running inside Axiovarn or QEMU. All tests are host tests.

## 7. Test results (HOST-TESTED, 2026-11-28)
Run by L13-W07 on a scratch copy (`git archive agent/L13-T040` into a mktemp directory, tip 86fde68e), command `make -C userspace/ai clean test`, on the build host, exit status 0. Not run inside Axiovarn or QEMU. No code was changed by the runner.

| Test | Result |
|---|---|
| tests/test_aicfg.c | 77 passed, 0 failed |
| tests/test_axai.sh | 37 passed, 0 failed |
| tests/test_aictl.sh | 57 passed, 0 failed |
| tests/test_store.sh | 19 passed, 0 failed |
| tests/test_independence.sh | 5 passed, 0 failed |
| tests/test_hygiene.sh | PASS (15 files scanned) |

Final line of the run: `OK: 6 tests passed (HOST-TESTED, not run in Axiovarn/QEMU)`. The independence test covers: static scan of core paths found no AI references (0 allowlisted); `axai` imports no network or process-spawn symbols (29 undefined symbols checked) and neither does `aictl` (47 checked); an end-to-end `disabled` and a missing-config run left the tree untouched except ai/mode, ai/status/mode and ai/status/state.

Limits of this evidence: it shows the phase 0 userspace code behaves as tested on the host. It does not show anything about the kernel, init, boot, QEMU, or the absence of AI dependencies outside the files the static scan covers.
