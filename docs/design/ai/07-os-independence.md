<!-- SPDX-License-Identifier: MIT -->
# AI design 07: OS independence from AI

Author: L13-W07 (task T028). Design only, no code. Labels: DECIDED (JJ or docs), PROPOSED (this doc and the L13 rulings in 15-review), UNVERIFIED.
Names follow 15-review: CLI `aictl`, boot parameter `ai=<mode>`, daemons `aimoded`, `aid`, `ai-broker`, `ai-audit`, ceiling and policy in `/etc/ai/`, `/ai/mode` read-only effective value, telemetry level in `/etc/telemetry/level`.

## Fixed inputs
- DECIDED (Q65): AI is a fundamental but fully toggleable subsystem; modes disabled, assistant, integrated, autonomous. Disabling it must not impair ordinary OS functions. Inference need not be in the kernel.
- DECIDED (PHILOSOPHY): no forced AI integration; ordinary computing never depends on AI; telemetry is opt in, level 0 default.
- DECIDED (ARCHITECTURE): human controlled recovery and shutdown stay outside any AI's authority.

## 1. Dependency rules
**Core set**: boot, login, installer, `ax` package manager and updates, snapshots and recovery, init and service management, networking, filesystems, logging, console and desktop session start, shell, shutdown.

**Definition (D8)**: an "AI process" is every process of the AI subsystem except `aimoded`. `aimoded` is non-AI (it holds no model, only mode and kill authority) and always runs. In `disabled` no AI process and no AI socket exists.

- R1 PROPOSED (D1): no core component may call, link or wait on AI. The only permitted contacts, which the R7 check tests exactly: (a) init evaluating a start condition on `/etc/ai/mode` for AI units; (b) the installer and settings writing config and package-group selection; (c) `aimoded` writing the effective value to `/ai/mode` and `/ai/status/`. Core reads of `/ai` beyond these are forbidden; optional clients (R3) must treat a missing or unreadable file as "AI off" without blocking.
- R2 PROPOSED: core packages must not declare a dependency (hard, soft or `recommends`) on any AI package; `ax` rejects such a package into core and extra at repository build time. Third-party repositories are not checked by us (open question 3).
- R3 PROPOSED (D5): no hook or script in any core package, including package and update hooks, may call AI (`aictl`, `ai-ask`, sockets). An assistant explaining a failed update reads logs afterwards, started by the user. Status indicators (console status line, panel) are separate optional clients, never code in the console driver, compositor or login path; they are not in the boot or login critical path (D2). Permission prompts use the generic elevation surface with AI as one client, not compositor AI code (D3).
- R4 PROPOSED: the kernel, bootloader, initramfs and installer images contain no inference runtime and no model. Inference runs in userspace (`aid`), consistent with Q65 and section 13.
- R5 PROPOSED: AI acts on the system only through ordinary capabilities and explicit grants held by `ai-broker`. In `disabled` no grants are active. Recovery and shutdown are never grantable to AI (DECIDED). A recovery or safe boot implies `ai=disabled`.
- R6 PROPOSED (D4): the recovery path must work if `/ai` and `/etc/ai` are missing, corrupt or unmounted. Recovery may show the audit log only through an optional, failure-tolerant plain-file viewer; it never depends on it. User data, settings and snapshots stay in ordinary formats readable without AI.
- R7 PROPOSED: CI checks. (i) A QEMU test boots, logs in, installs a package, snapshots and restores, updates and shuts down with the AI subsystem absent, and asserts success. (ii) A static scan of core manifests, units and hook scripts asserts the only AI contacts are those listed in R1. (iii) With `ai=disabled`, no AI process or socket exists (matches section 14 G1). Not built yet (UNVERIFIED until it exists).
- R8 PROPOSED (D5): clients of the AI socket use short timeouts and return an error rather than block, since socket activation would otherwise block a client until `aid` starts. Core packages ship no `ai-ask` calls.

## 2. Removing AI entirely
- Runtime, PROPOSED: mode `disabled` (`aictl mode disabled`, settings, recovery shell, or `ai=disabled`/`ai=off` at boot) stops and masks all AI units except `aimoded`, activates no grants, loads no model, has no background network or CPU use. `aimoded` logs the mode change into the system log (T011), not `ai-audit`, which is not started in `disabled` (D8). It takes effect without reboot. The ceiling is a plain file in `/etc/ai/`; a missing file means `disabled`.
- Install time, PROPOSED (A7): two separate things. (1) Package group: the installer asks neutrally whether to install the AI packages; no installs none and downloads no model. The AI edition pre-selects the group but never silently. (2) Mode: the ceiling is `disabled` unless a person picks otherwise at the first-run step; skipped or unattended means `disabled`. Installing the group does not change the mode default. Whether this satisfies "no forced AI" for the AI edition is a JJ and Atlas call (open question 4).
- Uninstall, PROPOSED (B5): `ax remove ai` removes `aimoded`, `aid`, `ai-broker` and `ai-audit`, and offers deletion of models, `/ai` and `/etc/ai` data. No component resists removal (DECIDED, PHILOSOPHY).
- Build time, PROPOSED: a Kconfig option for AI support. When off, no AI packages, units or `/ai` exist. Core builds and passes tests with it off; this is the reference configuration for R7. Name is open (question 1).
- Telemetry: the level is an OS setting in `/etc/telemetry/level`, outside `/ai`, so removing AI cannot change it. AI never enables telemetry and prompts, context and memory are never payload at any level (DECIDED level 0 default; 05).

## 3. Failure behavior
AI failure is isolated, visible and never escalates into an OS failure. PROPOSED.
- AI service crash: the supervisor restarts with bounded backoff (numbers UNVERIFIED). No core service is restarted or blocked.
- Fallback (A4): after a non-recoverable failure, expiry or reboot, an autonomous agent drops to `integrated`. If the bounded restart count is exhausted, that agent drops to `disabled`. Never upward. This answers the earlier question of which mode a failure drops to. Effective mode after a rollback is treated like a boot (A12, section 03).
- Absent service: front ends show "AI unavailable" and fall back to non-AI behavior with short timeouts (R8).
- Runaway inference: rlimits plus the `aid` watchdog for the first release (A11), so AI cannot starve core services; AI processes are killed first on memory pressure (mechanism UNVERIFIED).
- Model file missing or corrupt: the service refuses to load, logs, stays down. No automatic redownload.
- Actions in flight are abandoned, not retried blindly; the audit log and per task snapshots (section 11) let the user review or roll back.
- Recovery: the boot menu and recovery shell always offer "start without AI"; a failed AI start never blocks boot to login.

## Alternatives rejected
- In-kernel inference or AI scheduler hooks: contradicts Q65 and risks a boot dependency.
- Soft AI hooks in login or update that degrade quietly: still code and timeouts on the critical path (R1, R3).
- Disabling by hiding the UI only: services and models would remain.
- A runtime switch as the only mechanism: build and install time removal is also needed.

## Open questions
1. Final name of the build option and the `ax` AI package group (L13 with T012).
2. Exact restart, backoff and resource limit values, and the memory-pressure mechanism, need measurement once limits exist.
3. How packages from third-party repositories with AI dependencies in core-like roles are surfaced to the user (L13).
4. Whether the AI edition pre-selecting the package group counts as "no forced AI" (JJ and Atlas, 15-review C6).

Round 2: rulings applied A1, A3, A4, A5, A6, A7, A11, A12, B5, D1, D2, D3, D4, D5, D8
