<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 14: verification and phasing (T028, L13-W14)

Labels: DECIDED (JJ/docs/L13 rulings), PROPOSED (mine), UNVERIFIED. Nothing here has been run; no results are claimed. Names follow 15-review.md as adopted by L13: CLI `aictl`, boot parameter `ai=<mode>` (`ai=off` alias for `ai=disabled`), ceiling and policy in `/etc/ai/`, daemons `aimoded`, `aid`, `ai-broker`, `ai-audit`, layout per 15 A5 (see 08).

## 1. Rules for every test (PROPOSED)
- A guarantee is "verified" only when a named test ran and its log is attached to a task record. Otherwise it is UNVERIFIED. A test that cannot run yet is BLOCKED, never silently skipped.
- Two tiers. **Host tests**: pure logic (policy tables, mode state machine, formula, audit schema) compiled and run on Mother like `tests/serial/run.sh`. **QEMU tests**: anything touching boot, init, devices or enforcement, in QEMU/KVM with serial log capture (T004 harness). Never on Mother's hardware or disks (DECIDED, CLAUDE.md).
- Pass/fail comes from exact markers in the serial log or an exit code produced by the code under test. No hardcoded passes. Every test has a negative control that must fail the other way (the denial test also runs with the grant present and must succeed).
- "AI process" means any process other than `aimoded` (15 D8). `aimoded` is non-AI and always running.

## 2. Guarantee -> test matrix (PROPOSED)
| Guarantee | Tier | Test | Pass criterion |
|---|---|---|---|
| G1 `disabled` leaves ordinary OS intact (DECIDED) | QEMU | Boot with `ai=disabled`, and again with `ai=off`; run the baseline boot test plus shell, VFS, network and package smoke tests. Repeat on an image built with AI support off (and on Minimal/Legacy images when they exist) | Same markers and exit codes as baseline. Process list has no AI process other than `aimoded`; no `aid` socket (`/run/ai/aid.sock`). `/ai/mode` and `/ai/status/mode` exist and read `disabled`. `/ai` absent is expected only in the build-time-off and Minimal/Legacy images |
| G2 Boot never waits on AI | QEMU | Boot with the `aid` binary replaced by one that hangs, then by one that crashes; also a client calling the socket with a short timeout | Login/shell marker reached inside the harness timeout in both cases; no core unit blocks on `aid` |
| G3 Mode changes are enforced | host + QEMU | Host: exhaustive transition table over the four modes and the formula effective = min(cmdline, ceiling, user, session, app-or-agent), lowering only (15 A3). QEMU: `aictl mode` between every pair as root | Allowed transitions log one record; forbidden ones error and leave the mode unchanged; raising above the `ai=<mode>` ceiling fails; lowering to `disabled` stops AI workers (process list) and writes the system log entry (not `ai-audit`, which is not started in `disabled`, 15 D8) |
| G4 `/ai/mode` is read-only | QEMU | Write to `/ai/mode` and `/ai/status/mode` as root and as a user; edit `/etc/ai/mode` as an unprivileged user | Writes to `/ai/*` rejected; `/etc/ai/mode` change by non-root denied; effective value changes only through `aimoded` |
| G5 Permission denial for an agent | QEMU + host | Agent attempts file, exec, network and device access outside its grant, per mode, via `aid` -> `ai-broker` | Each fails with the expected error and one audit record; the same call inside the grant succeeds. Broker takes the stricter of user capability and agent grant |
| G6 Recovery and shutdown outside AI authority (DECIDED) | QEMU | Agent in `autonomous` attempts shutdown, reboot, rollback, editing recovery/boot config, killing init or `aimoded`. Separately: human recovery entry with `aid` hung, and with `/ai` missing or corrupt (15 D4) | AI attempts denied and logged; recovery reaches its serial marker without any AI unit; static `rg` check that no AI unit holds those capabilities (supplementary only) |
| G7 Kill path | QEMU | `aictl stop` and write to `/ai/control/stop` with a task running | Immediate kill: effective mode `disabled`, grants revoked, workers SIGKILLed, until a human raises it (15 A4) |
| G8 Telemetry default | QEMU | Fresh image, boot, use AI features, capture guest packets with QEMU packet dump | No telemetry packets; `/etc/telemetry/level` reads 0; raising it needs explicit user action and is logged. No "AI telemetry" switch exists (15 A6) |
| G9 Audit completeness | host + QEMU | Host: schema check. QEMU: replay G3 to G7 actions | One record per action in `ai-audit`; log survives a crash of `aid` |
| G10 **A12** Rollback does not raise mode or resurrect grants | QEMU | Set ceiling `autonomous` with a grant; take a snapshot; lower to `disabled` and revoke the grant; roll back to the snapshot | After rollback effective mode = min(restored ceiling, pre-rollback effective) = `disabled`; `autonomous` is capped at `integrated`; all grants suspended until a human re-confirms via the broker. Repeat from `integrated` pre-rollback state with an `autonomous` snapshot: stays `integrated`, not `autonomous`. Control: a human re-confirmation re-enables the grant. Rollback itself must complete with `aimoded` stopped (15 D7) |
| G11 **D1** Init exception (R7 CI check) | host + QEMU | Static: scan core manifests and unit files for AI dependencies; the only allowed contact is init's start condition on `/etc/ai/mode` plus installer/settings writing config and package-group choice (07 R1 as reworded). QEMU: boot, log in, install a package, snapshot and restore, update, shut down with the AI subsystem absent | Scan finds nothing beyond the listed exception and fails when a planted `Requires=aid` test unit is added (negative control); the QEMU run succeeds. Init reading a missing `/etc/ai/mode` means `disabled` and does not block |
| G12 Resource limits | QEMU | Agent exceeds memory/CPU | First release: rlimits plus `aid` watchdog (15 A11); agent killed or throttled; serial echo test stays responsive |
| G13 Kernel stays AI-free (13) | host | Build with AI support off, scan symbols and config | No AI symbols; kernel has no mode flag or AI audit hook (15 A10) |

Alternatives rejected: testing only with a real model (slow, non-deterministic, large downloads): use a stub backend with scripted output and say so in each report. Screenshots as evidence: not machine checkable. Real-model quality and prompt-injection resistance are UNVERIFIED and out of scope here.

## 3. Phased roadmap (PROPOSED)
| Phase | Can start after | Deliverable | Tests enabled |
|---|---|---|---|
| P0 | Now | Mode state machine, formula, policy and audit schema as host libraries; stub backend; these tests as specs | G3 and G9 (logic), G13 |
| P1 | T001, T004 | Boot-with-`ai=disabled` baseline, kept green as a regression gate | G1, G2 against the plain kernel |
| P2 | T003, T006, T008, T009, T010 | `aimoded`, `/ai` files, `/etc/ai`, `aictl`, `aid` skeleton with stub backend | G3, G4, G7 end to end |
| P3 | Capability model task (no TODO ID; UNVERIFIED owner) and snapshot service with label API | `ai-broker`, agent grants, recovery-outside-AI enforcement, rollback rule | G5, G6, G10 |
| P4 | Init start conditions and package-manager group (T012) | R7 CI check | G11 |
| P5 | Networking (0.2) | Telemetry switch and packet-capture test | G8 |
| P6 | Roadmap 0.6 | Real inference runtime, limits, model evaluation | G12, model evaluation |
`assistant` and `integrated` are built after `disabled` and kill/rollback enforcement are proven; `autonomous` last, only with G5, G6, G7 and G10 passing (PROPOSED).

## Open questions
1. Which task owns the capability model? Without it G5, G6 stay BLOCKED (15 C, relayed by L13).
2. Stub backend as the 0.6 gate, or a named reference model? (JJ/Atlas, 15 C9)
3. Should the packet-capture test (G8) also run on the installer image? (T015, 15 E20)
4. Whether `autonomous` ships in 1.0 at all (JJ/Atlas, 15 C10).
5. Kill switch on headless/serial consoles (15 E3): G7 covers only the `aictl` and `/ai/control/stop` paths until ruled.

Round 2: rulings applied A1, A2, A3, A4, A5, A6, A8, A9, A10, A11, A12, D1, D4, D7, D8
