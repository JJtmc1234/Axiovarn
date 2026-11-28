<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 15: review of sections 01 to 14 (T028, L13-W15)

Reviewer: L13-W15. Read at agent/L13 with 03 (a29719a7) and 04 (119b1628) final. Design review only. Nothing was run. Labels: DECIDED (JJ/docs), PROPOSED (my resolution), UNVERIFIED. References are `NN §section` or `NN:line` as numbered by `cat -n` on that file. Source of DECIDED facts: PHILOSOPHY.md, ARCHITECTURE.md, DECISIONS.md (Q65 resolution of 2026-11-28; telemetry levels 0 to 9 default 0).

## A. Contradictions between sections

### A1. Boot parameter (confirmed)
02:16 `ai=disabled|assistant|integrated|autonomous` (a ceiling for that boot, lower only). 14 G1 uses `ai=disabled`. 12 §5 (line 38) uses `ai=off`.
PROPOSED: one parameter `ai=<mode>`, with `ai=off` accepted as a documented alias for `ai=disabled`. A recovery or safe boot implies `ai=disabled` (03 §4 Boot, 07 R5).

### A2. CLI name (confirmed, four names plus a fifth)
`ai-mode` (02:15 and §2), `ax-ai` (12 §7 and 11 §4: `ax-ai history|verify|undo`), `aictl` (03 §5 and 04 §5: `aictl stop`), `ai-ask` (06, pipe helper). Also `ax model ...` in 09 and `ax` AI package group in 07, which is the package manager, not a control tool. 14 does not name one.
PROPOSED: `aictl` is the single control tool (`mode`, `status`, `stop`, `grants`, `apps`, `log`, `history`, `verify`, `undo`). `ai-ask` stays a separate prompt helper because it is a client, not a control. `ax` is reserved for package operations (`ax model`, `ax install ai`). Drop `ai-mode` and `ax-ai`: the `ax-` prefix suggests part of the package manager and would be an AI hook in a core tool (see D5).

### A3. Where the mode lives (confirmed, broader than listed)
- 02:13-16 `/etc/ai/mode` = ceiling (root), `~/.config/ai/mode` = user, `/ai/mode` = effective, read-only, owned by `aimoded`; a write to it is rejected (02:52).
- 03:13 `/ai/mode` is the root-writable human-only ceiling itself. 03 §4 Boot: "restored from `/ai/mode`".
- 08:16, 08:43 `/ai/mode` is the system default and writable ("setting `/ai/mode` to disabled"). 08:18 also puts mode in `/ai/config/ai.conf`.
- 12:14 `/ai/config/mode`.
- 07:22 "plain config file under the normal config layer, so a snapshot restore restores it".
- 06 now says `/ai/mode` is owned by `aimoded` (agrees with 02).
- 08 "Alternatives rejected" rejects `/etc/ai` outright, while 02 and 06 (per-uid quotas "from config in `/etc/ai/`") depend on it.
- The effective-mode formula differs: 02:17 min(cmdline, etc, user, session); 03:13 min(system, user, agent grant); 12:13 min(system, user, app).
PROPOSED: (1) persistent ceiling and policy in `/etc/ai/` (`mode`, `policy.d/`, `grants/`, `telemetry` is NOT here, see A6); (2) `/ai/mode` is the read-only effective value written only by `aimoded`; `/ai/config` is a symlink to `/etc/ai` for discoverability; (3) formula: effective = min(cmdline, ceiling, user, session, app-or-agent), all lowering-only, ordered disabled < assistant < integrated < autonomous; (4) 08's "delete `/ai` is always safe" still holds, because `/etc/ai` is also optional and a missing file means `disabled` (08:61). Needs 08 to drop its `/etc/ai` rejection.

### A4. Autonomous after reboot / failure / expiry (confirmed, plus residuals)
- 03:43 and 04 §9: autonomous drops to integrated on reboot, grants suspended until re-confirmed. 07 §3 (line 34) says an AI fault drops to assistant or disabled, "never upward", and asks which (07 Q2). 03:42 says a crash is a drop to disabled for that agent. 03 and 04 final: expiry drops to integrated (graceful path).
- Residual 1: 08:43 introduces `config/autonomous.ack`, a persistent root-created file. Together with a persisting ceiling file, it is unclear whether reboot rewrites the ceiling, ignores the ack, or needs a second per-boot confirmation. 02:21 uses a typed phrase instead of an ack file.
- Residual 2: kill switch is now consistent between 03 §5 and 04 §9 (disabled + revoke + SIGKILL, immediate). But 04:40 still says "Reverting mode to `disabled` uses the same path", which contradicts 03 (an ordinary lowering to disabled is the graceful 10 s path). Also 04 §5(a) `/ai/control/stop` does not say it sets the mode to disabled; 03 §5 says it does. 02:31 lists a different kill switch (`ai-mode set disabled`, key chord, bootloader) and does not mention `/ai/control/stop`, and says running processes are "signalled and then killed after a grace period", i.e. graceful, not the immediate kill of 03/04.
- Residual 3: stale cross references. 04 §9 header cites 7baab786, 03:29 cites fd35f0ea; 03 open questions are numbered 1, 3, 5, 4, 6 (2 is gone); 04:60 "answering 03 open question 4" now points at a question that only records the answer.
- Residual 4: grant expiry. 04 and 03: mandatory, default 1 h, UI max 30 days, no auto-renewal. 12:32: "Grants expire only if the user set an expiry" and "Always" grants in `/ai/config/grants`. 02 Q2 asks for an autonomous time limit. These conflict for autonomous grants (12 may be right for assistant and integrated, which 04 says use the same machinery).
PROPOSED: all non-recoverable failures and expiries drop the affected agent to `integrated` for autonomous (so expiry, failure and reboot behave identically), and to `disabled` for that agent only after the bounded restart count (06, 07) is exhausted. The ceiling file is not rewritten by reboot; effective mode is capped at integrated until a per-boot confirmation (a runtime file under `/ai/runtime/`, not persisted). `autonomous.ack` is renamed in 08 to "ceiling consent" and is separate from that per-boot confirmation. `aictl stop` and `/ai/control/stop` both mean the kill path and set the ceiling's effective value to `disabled` until a human raises it. 02 §3 and 04:40 are reworded to match 03 §5. 12:32 gets "mandatory expiry in autonomous" (04 §9 wins; 12 is the weaker section). Fix the stale refs.

### A5. `/ai` paths (confirmed, bigger than W05 vs W08)
| Item | Where it is placed |
|---|---|
| Telemetry level | 05:18 `/ai/policy/telemetry`; 08:18 `/ai/config/ai.conf` |
| Memory | 05:45 `/ai/memory/<user>/`; 08 `state/memory` (system agents) and `users/<name>/memory` -> `~/.ai` (per user) |
| Context | 05:51 `/ai/context/<app>/`; 08 `users/<name>/context` |
| Audit | 11:20 `/ai/audit/YYYY-MM-DD.jsonl`; 08 `/ai/state/audit/`; 02:51 `/ai/log/` holds events; 08 also has `log/` |
| Status | 02 and 06: `/ai/status` single file; 12:27 `/ai/status/{mode,model,active,network,sensors}`; 08 `runtime/status/` |
| Grants | 04:20 files under `/ai` via grant tool; 08 `policy.d/`; 12:32 `/ai/config/grants` |
| Control and tasks | `/ai/control/stop` (04), `/ai/tasks` (03), `/ai/backends/` (06): none are in 08 |
| Sockets | 06 `/run/ai/aid.sock`; 08 `runtime/sock/` |
| Models | 08 `models/<model-id>/`; 09 `models/<name>/<version>/`, `active/<role>`, `local/` |
| Disabled state | 07:22 `/ai` has only a status file; 14 G1 `/ai` absent or empty; 02 `/ai/status` is `absent`; 08 `/ai` keeps config and data |
PROPOSED canonical layout, owned by 08 and referenced by all: `/ai/mode`, `/ai/status/` (directory, one file per fact, 12 wins), `/ai/control/stop`, `/ai/tasks/`, `/ai/runtime/` (tmpfs: `sock/`, `pid/`), `/ai/backends/`, `/ai/models/<name>/<version>/` with `active/` and `local/` (09 wins), `/ai/state/{memory,audit}/`, `/ai/log/`, `/ai/cache/`, `/ai/users/<name>` -> `~/.ai` with `{config,memory,context}` (so 05's `/ai/memory/<user>` and `/ai/context/<app>` become `~/.ai/memory/` and `~/.ai/context/<app>/`). Ceiling and policy in `/etc/ai/` (A3), grants in `/etc/ai/grants/`. The socket is `/run/ai/aid.sock`; `/ai/runtime/sock` is a symlink to it. Telemetry level does not live under `/ai` (A6). In `disabled`: `/ai/mode` and `/ai/status/mode` exist with value `disabled` (written by `aimoded`), all other `/ai` content is dormant data, no AI process runs. 14 G1 is adjusted to "no AI process and no socket" rather than "`/ai` absent". `/ai` absent is only the build-time-off or Minimal/Legacy case (02:42, 07 §2).

### A6. Telemetry placement and meaning
05:18 and 08:18 put the OS telemetry level in `/ai`; 05 says telemetry is OS to outside and independent of AI mode, and 07:26 says AI never enables telemetry. 12 §9 adds a separate "AI telemetry" switch, which 05 §1 contradicts (AI prompts, context and memory are never telemetry payload at any level).
PROPOSED: the telemetry level is an OS setting in `/etc/telemetry/level` (core owns it, so deleting `/ai` cannot change it). 12 §9 is reworded: there is no AI telemetry. Any AI-related reporting is just a telemetry level (4 to 9) that JJ defines, and never contains prompts, content or memory (05:17).

### A7. Default mode and install flow (confirmed, three install mechanisms)
02 §4: default ceiling `disabled` except the AI edition `assistant`. 12 §2: first run shows an AI step with `disabled` preselected, unattended install gives `disabled`. 03:14: fresh install is `disabled` until opt-in. 07 §2: installer asks whether to install the AI subsystem (neutral text), no = no packages. TARGET.md lists the AI edition and says editions can be switched without reinstalling.
PROPOSED: two separate things. (1) Package group: the installer asks neutrally whether to install AI packages (07). The AI edition pre-selects the group, never silently. (2) Mode: the ceiling is `disabled` unless a person picks otherwise at the first-run step (12). In the AI edition the first-run step may order `assistant` first, but it is still an explicit choice, and unattended or skipped means `disabled`. This keeps 02's AI-edition default only as "packages present", not as a changed default. Whether that counts as "no forced AI" for the AI edition is a JJ/Atlas call (see C).

### A8. Trusted consent prompt (confirmed, six answers)
04 §4: elevation path (graphical or sudo-style) on a trusted input path. 10 T7 and T10: broker generates the confirmation text from the real call parameters, secure-attention path. 12:33 and 12 Q2: a "trusted system component", compositor or privileged service undecided. 06:29: an "executor client" runs the call under normal permissions (who prompts is not said). 03: a "confirmation screen" for raising. 12 §4 also wants the same consent surface for grants.
PROPOSED: one component, the **permission broker** (non-AI, privileged, small, Rust per 10 T7), owns T2 prompts, grant creation and renewal, and raise-mode confirmations. It builds the prompt text from structured parameters (10 T10). It is displayed by the same trusted surface the OS uses for graphical elevation (not an AI-specific compositor feature), and on text consoles by a tty-level secure prompt. The model, `aid` and the executor client never render it. Whether that surface is isolated from synthetic input under Wayland is UNVERIFIED (04:34, 10 Q4, 12 Q2) and goes to the desktop team via L13.

### A9. Component names and who does what (not in L13's list)
Names in use: `aimoded` (02, 06), `aid` (06), `ai-broker` (08), "policy engine" (04), "agent broker" (06 sock path), "tool broker" (10), "executor client" (06), audit writer (11), "privileged broker with fixed operations" (04 §7). 06:29 says `aid` does not execute tool calls and an executor runs them under the user's permissions; 04 says an agent is its own unprivileged principal with grants; 10 says the broker checks the invoking human's capability. These three enforcement stories differ.
PROPOSED glossary: `aimoded` (mode and kill authority, no model), `aid` (inference supervisor, no policy of its own), `ai-broker` (policy engine plus fixed privileged operations plus the permission prompts of A8, checks the invoking user's capability and the agent's grant, takes the stricter), `ai-audit` (11's writer). Tool calls go: agent -> `aid` returns proposal -> `ai-broker` checks and runs or prompts. 06, 04 and 10 each adopt this wording. Kernel enforcement stays as generic capabilities (13).

### A10. Kernel involvement
01 §Component map: `/ai` is a kernel VFS node, capability and audit hooks and the mode switch plus kill switch are kernel (a "kernel flag"). 13 position: the kernel has no AI feature, no mode flag, no AI audit hook, `/ai` is plain files. 04:40 and 04 §5(b): the kill chord is "handled by the kernel/input layer". 06 Q1 mentions a synthetic filesystem and a symlink fallback. 02 says `aimoded` watches files, which needs a file-change notification facility that 13 does not list.
PROPOSED: 13 wins and 01's component table is corrected: `/ai` is a plain directory populated by `aimoded` and `aid` (or `/run/ai` plus symlink, 06's fallback), mode and kill are userspace (`aimoded`, `aictl`) acting through generic capabilities and signals, audit hooks are the generic T011 events (13). The key chord is a generic "secure attention key runs an init-configured action" (SysRq/SAK style), not an AI feature; 13 must confirm. Add to 13's dependency list: file-change notification (02), and a generic hotkey action path.

### A11. Resource limits
04:37 and 10 T11 assume cgroup-like CPU and RAM share. 13 defers cgroup-like limits and offers rlimits plus process groups. 06:34 already says `aid` watchdog enforces the rest.
PROPOSED: 04 and 10 reword to "rlimits plus `aid` watchdog" for the first release, with budgets tracked in `ai-broker` and `aid`, not the kernel.

### A12. Snapshots and rollback
08 §Snapshots: `config/`, `policy.d/` snapshotted so rollback restores policy; memory snapshotted but flagged; `audit/` never rolled back. 05:46: AI state directories excluded from snapshots by default. 11: audit chain head anchored into each snapshot, AI snapshots labelled `ai:<action_id>`, per task. 04 §3 T1: reversible writes covered by automatic snapshot (per action in effect). 07:22: restore restores the mode.
Gaps: (1) A system rollback restores an older ceiling and grants. A rollback can silently raise `disabled` back to `integrated` or `autonomous`, or resurrect revoked grants. (2) 05 and 08 disagree on whether AI state is snapshotted.
PROPOSED: after any rollback treat it like a boot: effective mode = min(restored ceiling, pre-rollback effective mode), autonomous capped at integrated, all grants suspended until a human re-confirms. Memory follows 08 (snapshotted, flagged, recovery asks), cache and weights excluded, which also resolves 05 (state dirs not blanket excluded; deletion limits for secure erase are documented per 05:46). T1 reads "per task snapshot" (11).

## B. Gaps against PHILOSOPHY.md and Decision 65
Decision 65 resolution (DECISIONS.md 2026-11-28): fundamental but fully toggleable subsystem, four modes, disabling impairs nothing, inference need not be in the kernel.
1. "Everything is customizable" vs fixed T3 list (04 §6) and fixed deny of recovery/shutdown/rollback capabilities (13). 04:104 says "no override flag". PHILOSOPHY also says no artificially restricted admin access. 04 §7 saves this partly (root is never bound by AI policy, so a human admin can do everything). 13 Q1 asks about owner override. See C5.
2. "No artificially restricted administrative access": 05 §6 (root has no convenient read path to a user's AI memory, flagged in 05 Q2), 08 (user dirs 0700, system agents cannot read), 11 (audit append-only; user as root can still edit, which 11 §3 accepts). 12:26 says the owner cannot remove the AI indicator while AI is active, which restricts customization. See C.
3. "No silent config overwrite": 02:22 covers `/etc/ai`; 08 and 12 need the same wording for `policy.d`, grants and `ai.conf` on package update. A rollback restoring config (A12) is a form of silent change.
4. "No mandatory accounts / no unnecessary proprietary dependencies": 05 §4 and 06 remote backends need no account (good). 09 relies on GGUF and non-OSI model licenses (09 §4); the OS does not enforce licenses (09:36). No gap, but the legal question of weights goes to JJ (09 Q3).
5. "No application can be made impossible to uninstall": 07 covers the AI package group and models. Nothing says the audit and `aimoded` can be removed with the subsystem. PROPOSED: `ax remove ai` removes `aimoded`, `aid`, `ai-broker`, `ai-audit`, and offers the `/ai` and `/etc/ai` data deletion (07:23); 08 table has no row for removal of the audit service.
6. Decision 65 itself: section 01 §Component map is the architecture proposal; but 01 and 13 disagree (A10), so the "architecture" is not yet one design. After A10 is fixed this is closed.
7. Missing coverage: nobody specifies how packages and updates declare AI support (07 R2 only forbids core dependencies); how third-party repository packages are warned (07 Q3, UNVERIFIED); sensors indicators for apps that hold raw device access (12 Q4); multi-user and service accounts (02 Q3, 04 Q4); accessibility is covered (12 §8).

## C. Decisions only JJ or Atlas can make
1. Remote inference: allowed at all, and default? Every section says off until configured (01, 05 §4, 06, 10 T5), but 05, 10 Q5 and 12 Q5 all ask whether it is allowed. PROPOSED default: allowed, off, explicit per-endpoint opt-in (05 §4).
2. Admin lock at `disabled`: can an admin pin a user below the ceiling on a shared machine? 02's ceiling lets root cap everyone; 12 Q1 asks about locking a specific user or per-app. PROPOSED: yes as an opt-in policy file, ceiling per user in `/etc/ai/users/<name>`.
3. Root versus per-user AI memory: can root read it? 05 Q2 and 08 conflict with PHILOSOPHY. PROPOSED: root can read (no artificial restriction) but only by explicit command that is audited, no convenient path or background access by AI helpers.
4. Telemetry levels 4 to 9 (05 §1 reserved). Needs a public table before each ships. JJ or Atlas defines.
5. Can the owner override the fixed AI deny on recovery, shutdown, rollback (13 Q1, 04 §6)? PROPOSED: no capability exists for AI principals at any setting (DECIDED human-only recovery); a human admin keeps full authority as root.
6. Whether the AI edition may default to `assistant` (02 §4) or must also ask first (A7).
7. Indicator that the owner cannot remove while AI is active (12:26) versus "everything is customizable".
8. Model licensing and legal status of weights (09 Q3), and whether Axiovarn repositories may host use-restricted models (09:34).
9. Stub backend as the 0.6 gate or a named reference model (14 Q2).
10. Whether `autonomous` ships in 1.0 at all (14 says last, only with G5 and G6 passing).
Missing tasks to relay: a capability model task (13, 04 Q1, 14 Q1; without it G5 and G6 stay BLOCKED); an IOMMU task (13 Q3); Unix sockets with peer credentials (13, added in the final commit); file-change notification (A10); a trusted input path or secure-attention task (04 §4, 10 Q4, 12 Q2); a snapshot service with path-level restore and a label API (11 Interfaces); a synthetic-file or `/run/ai` decision with L07 (06 Q1); a package manager decision on model packages and key format (T012, 09 Q1, Q79).

## D. Paths where a core step could depend on AI
Rule under review: 07 R1 to R7. Findings, most serious first.
1. **R1 contradicts the design of init.** 07 R1 says no core-set component may read `/ai`. But 02 §3 and 06 start AI services "only when the effective mode permits", so init (core) must read the mode. PROPOSED: R1 is reworded as "no core component may call, link or wait on AI; the only permitted contact is init evaluating a unit start condition on `/etc/ai/mode` and the installer and settings writing config and package-group selection". List this exception in 07 so the CI check (R7) can test it.
2. **Console status line and panel indicator (12 §3).** The text-console status line and desktop panel read `/ai/status` in `assistant` and above. The console and panel are core. They must treat a missing or unreadable file as "AI off" without blocking, and must not be in the boot or login critical path. PROPOSED: the indicator is a separate optional client, not code in the console driver or compositor.
3. **Trusted consent surface (A8, 12 Q2).** If AI consent prompts are implemented inside the compositor, desktop session start depends on AI policy code. PROPOSED: only the generic elevation surface, with AI as one client.
4. **Recovery reading `/ai/audit` (11:40).** "The recovery environment can read the audit log" violates 07 R1, 08:11 ("nothing under `/ai` needed to recover") and 07 R5. PROPOSED: recovery may display the log only as an optional, failure-tolerant plain-file viewer. The recovery path must still work if `/ai` is missing, corrupt or unmounted.
5. **Update path (07 R3).** "invoked by the user or by a service in a non-core path" is ambiguous; a package or update hook that calls an assistant is a dependency. PROPOSED: no hook scripts in core packages may call AI. The assistant explaining an update failure reads logs afterwards.
6. **Installer (12 §2, 07 §2).** The installer carries an AI step. It must be skippable, make no network call, download no model, and its absence must not block the install (12 §2 already says so). Installer images contain no runtime (07 R4).
7. **Snapshots and rollback (11 §5, A12).** The snapshot service is core; AI is only a client creating labelled snapshots. If the label API fails the AI action is refused, the snapshot service is unaffected. Confirm this direction in 11. Rollback must not wait on `aimoded`.
8. **Audit in `disabled` (11:28).** `ai-audit` keeps running in `disabled` to record the mode change. That is an AI-subsystem process running in `disabled`, contradicting 02, 06, 07 §2 ("stops and masks all AI units") and 14 G1 ("no AI process"). PROPOSED: the mode change is logged by `aimoded` into the system log (T011); `ai-audit` is not started in `disabled`. `aimoded` itself is non-AI and always running (02 §3); 14 G1 must define "AI process" as everything except `aimoded`.
9. **Models and packages (09).** Model packages are plain data with no scripts (09:12). `ax` update checks for models are off by default (09:53). `ax` recommending a variant from detected memory is local and not AI. No dependence found.
10. **Boot, login, shutdown.** 06 (socket activation, nothing waits on `aid`), 07 R1 to R5 and 14 G2 (hanging and crashing AI service binary) cover boot and shutdown. One gap: socket activation means a core client that connects to `/run/ai/aid.sock` blocks until `aid` starts. 07 R3 forbids core use, but the rule must also cover scripts and shell prompts that call `ai-ask` (12 §3). PROPOSED: clients use short timeouts (07:31), and nothing in core packages ships `ai-ask` calls.
No path was found where login or the package manager's own operation requires AI. The items above are places where wording or an implementation choice could introduce one.

## E. Consolidated open questions
Items marked [A] are answered by a PROPOSED resolution above and need the owning author to adopt it; [C] go to JJ or Atlas; [L13] need an L13 ruling; [T] depend on a task that does not exist.
1. Grace period and abortable/transactional contract (03 Q1, 02:32 revocation of open descriptors). [T] capability task.
2. Screen capture in assistant mode and its indicator (03 Q3, 12 Q4). [C]
3. Kill switch on headless and serial consoles (03 Q5). [L13]
4. Escalation to kill after the grace period (03 Q6). [A] yes, already PROPOSED in 03; A4.
5. Capability primitive names and the capability task owner (04 Q1, 14 Q1, 13). [T]
6. Trusted input path under Wayland (04 Q2, 10 Q4, 12 Q2). [T]
7. Default budget numbers (04 Q3, 10 Q3). Leave unset until tested (04). [L13]
8. Multi-user grants and per-user layers for service accounts (02 Q3, 04 Q4). [A] bounded by the granting user's permissions, already PROPOSED; service accounts open. [C]
9. Per-app mode (02 Q1, 12 Q6). [A] min formula in A3.
10. Per-action presets for assistant and integrated tiers (04 Q5, 10 Q2 which action classes users may whitelist). [L13]
11. Remote inference (C1), admin lock (C2), root memory (C3), telemetry 4 to 9 (C4), override of fixed deny (C5). [C]
12. Taint granularity (10 Q1), audit log format and retention (10 Q6, 11 Q3), prompt logging (11 Q1), signing or remote anchor (11 Q4), fail-closed for read-only assistant (11 Q5). [L13] (audit schema should reuse T011 per 13).
13. Memory format, memory read grants for system agents, model storage and quota, snapshot granularity, audit forwarding, service user names (08 Q1 to Q6). [L13]
14. Model package format, key format, Decision 79 trust root, licensing, installer default model (09 Q1 to Q6, 06 Q4). [C] for legal and default model; [L13] for the rest.
15. Does the VFS support a synthetic `/ai`, who owns it, and the fallback (06 Q1, 08 Q4). [L13] with L07.
16. Per-process limit syscalls, device-node names, group resource limit, IOMMU, mmap sizing (06 Q2, 13 Q2 to Q4). [T]
17. GPU API timeline (01 Q5, 06 Q5). [T] 0.6 graphics.
18. Build option and package group names (07 Q1). [L13] with T012.
19. Third-party repository packages with AI dependencies in core-like roles (07 Q3). [L13]
20. Packet capture test for the installer image (14 Q3). [L13] with T015.
21. Per-endpoint scope model weight in the first release (05 Q4). [C]
22. Snapshot exclusion for `/ai` and recovery interplay (05 Q3). [A] A12.

## Summary of confirmed corrections to L13's list
1 confirmed. 2 confirmed, plus `ai-ask` and `ax model`. 3 confirmed and wider (08's rejection of `/etc/ai`, three effective-mode formulas, 07's snapshot-restores-mode). 4 confirmed; kill switch is now consistent between 03 and 04 on the immediate path, but 04:40 and 02:31 still differ and expiry is contradicted by 12:32. 5 confirmed and wider (ten items in A5). 6 confirmed; also a third install mechanism in 07 §2. 7 confirmed, six different answers. New: A9 component names, A10 kernel involvement (01 vs 13), A11 cgroup-like limits, A12 rollback can raise the mode, A6 telemetry placement, and D1 (07 R1 contradicts init), D4 (recovery reads `/ai/audit`), D8 (`ai-audit` runs in `disabled`).
