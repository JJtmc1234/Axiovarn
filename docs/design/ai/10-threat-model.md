<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 10: threat model (T028, L13-W10)

Labels: DECIDED (JJ/docs or L13 rulings of round 2), PROPOSED (this doc), UNVERIFIED (needs testing). Design only; nothing here was run or measured. Section numbers refer to docs/design/ai/NN-*.md (01 overview, 02 toggle, 03 modes, 04 autonomous permissions, 05 privacy, 06 inference service, 07 OS independence, 08 /ai filesystem, 09 models, 11 audit and rollback, 12 user controls, 13 kernel surface, 14 verification, 15 review).

## 1. Fixed ground (DECIDED)
- Modes disabled / assistant / integrated / autonomous. Disabling never impairs ordinary OS functions (07). Inference need not be in the kernel (13: the kernel has no AI feature).
- Telemetry is an OS setting, `/etc/telemetry/level`, default 0 (05). There is no "AI telemetry".
- Human-controlled recovery, shutdown and rollback are outside any AI's authority (ARCHITECTURE.md, 04 §6, 13).
- Components: `aimoded` (mode and kill authority, no model), `aid` (inference supervisor, no policy), `ai-broker` (policy engine, fixed privileged operations and all consent prompts), `ai-audit` (11). CLI is `aictl`; boot parameter `ai=<mode>`; ceiling and policy in `/etc/ai/`; `/ai/mode` is the read-only effective value (02, 08).

## 2. Assets and trust boundaries (PROPOSED)
Assets: user files and credentials, the running session, system and package integrity, the recovery path, the user's attention. Principals: the user (trusted); the model, `aid` and agents (UNTRUSTED for authority); tool and plugin code (untrusted until signed and approved); all content the model reads (data, never instructions).
Single enforcement story (A9): tool calls go agent -> `aid` returns a *proposal* -> `ai-broker` checks it against **both** the invoking user's capability and the agent's grant, takes the stricter, then runs it or prompts. Neither the model nor `aid` executes or renders anything with authority. Kernel enforcement is generic capabilities (13), not AI-specific.

## 3. Threats and mitigations (PROPOSED)

| # | Threat | Mitigation (owner) | Residual risk |
|---|---|---|---|
| T1 | Prompt injection via files, web, mail, tool output | Retrieved content is tagged data and never enters the policy channel. Taint tracking in `ai-broker`: once tainted content is in context, side-effecting calls (write, send, exec, network) need fresh confirmation or a dry-run. Per-source trust labels in the UI (12). | Model-side detection is unreliable (UNVERIFIED); safety rests on the broker. |
| T2 | Confused deputy | Grants are per session, attenuated per task, short-lived (mandatory expiry in autonomous, 04 §9), non-transferable; the stricter of user capability and agent grant applies (04, 06). AI services have no standing access to /home and no setuid helpers. | Over-broad grants; defaults are read-only. |
| T3 | Malicious or tampered models | Models are packages verified by `ax` signatures under configurable trust (Q79, 09), hash pinned, plain data with no scripts (09). Loaded by `aid` into a sandboxed inference process with no network and a read-only model dir; safe tensor formats only. | Backdoored but validly signed model (UNVERIFIED detection); the broker still bounds effects. |
| T4 | Malicious plugins and tools | Manifest of capabilities, installed only with explicit admin approval via `ax` (07), run out of process in a sandbox (separate uid, syscall filter, filesystem view limited to granted paths). Admin can always uninstall (PHILOSOPHY; `ax remove ai`, 15 B5). | Kernel sandbox escape (general OS risk). |
| T5 | Data exfiltration | Inference and plugins default to no network. Egress only through `ai-broker`'s per-task allowlist; egress from a tainted context needs confirmation. Remote backends opt-in per endpoint and labelled (05 §4, 06). Prompts, context and memory are never telemetry payload (05). Egress is audited (11). | Covert channels through allowed destinations; remote providers see what is sent. |
| T6 | Runaway autonomous loops | Autonomous is opt-in with mandatory-expiry grants. Budgets (steps, wall time, files touched, spend) tracked in `ai-broker`; CPU, memory and file limits by rlimits plus the `aid` watchdog (A11, 06, 13), not cgroups. Repetition detection. Budget exhaustion halts and asks. Destructive actions need a per-task snapshot first (11). `aictl stop` and `/ai/control/stop` are the kill path (03 §5). Budget values are left unset until tested (04). | rlimits are coarser than cgroups. |
| T7 | Local privilege escalation through the AI service | No AI component runs as root or holds privileged capabilities; only `ai-broker` performs fixed privileged operations (04 §7). It refuses sudo or elevation on the model's behalf. Consent prompts use the OS's trusted surface for graphical elevation or a tty-level secure prompt, which no AI component renders or can feed input to (A8). Broker is small, non-AI and in Rust (PROPOSED). Plugins cannot exceed the invoking user's rights. | Broker bugs; whether the surface is isolated from synthetic input under Wayland is UNVERIFIED (04, 12; goes to the desktop team via L13). |
| T8 | AI interferes with recovery, shutdown or oversight | No capability for these exists for AI principals (DECIDED, 04 §6, 13). Mode change and the kill path act through `aimoded` and human input paths, are not tool calls, and an AI cannot edit `/etc/ai` ceiling or policy. Audit is append-only to AI (11). Recovery works with `/ai` missing and treats the audit log as an optional viewer only (15 D4). | Physical access. |
| T9 | Poisoned persistent memory | Memory (08, 05) is user-readable, editable, deletable, carries provenance and taint, and is snapshotted but flagged (15 A12); one "forget" wipes it. | Unreviewed stale entries. |
| T10 | Deceptive or fatigued confirmations | `ai-broker` builds prompt text from the structured call parameters, never the model (A8). Actions shown as diffs. | User fatigue; sensible defaults limit prompts. |
| T11 | Resource denial by inference | rlimits, lower scheduling priority and the `aid` watchdog (A11); `disabled` loads nothing (07). | Coarse limits (UNVERIFIED sufficiency). |
| T12 | Rollback raises the mode or resurrects grants (A12) | A system rollback restores an old ceiling and grants, which could turn `disabled` back into `integrated` or `autonomous`. Mitigation: after any rollback, treat it like a boot: effective mode = min(restored ceiling, pre-rollback effective mode), autonomous capped at integrated, all grants suspended until a human re-confirms; rollback never waits on `aimoded` (15 D7). Audit is never rolled back; its chain head is anchored in the snapshot (11). | Snapshot service must expose rollback events to `aimoded` (UNVERIFIED). |

## 4. Mode to risk mapping (PROPOSED)
- disabled: no AI process other than `aimoded`, no model loaded, `ai-audit` not started (15 D8); T1 to T12 do not apply except T8 and T12 safeguards.
- assistant: read-only by default, user-initiated; side effects only with per-action confirmation.
- integrated: user-chosen standing read grants; writes confirmed unless the user whitelists an action class (open, below).
- autonomous: requires T6 limits, snapshot before destructive actions, full audit, mandatory-expiry grants, and drops to integrated on reboot, failure, expiry or rollback (15 A4).

## 5. Alternatives rejected
- Model-side injection detection as the main defense (defense in depth only).
- Running AI as root or a privileged system service (T7).
- Model-written confirmation prompts (T10).
- Blanket "approve all" for autonomous (replaced by budgets and snapshots).
- In-kernel inference or an AI-specific kernel mode flag (13).
- cgroup-like limits in the first release (13 defers them).

## 6. Open questions
1. Taint granularity: message, span or document (15 E12).
2. Which action classes users may whitelist in integrated mode (15 E10).
3. Default autonomous budget numbers; left unset until tested (15 E7).
4. Trusted input path under Wayland (15 E6, depends on a secure-attention task).
5. Remote providers: allowed at all and default, a JJ/Atlas decision (15 C1).
6. Whether the owner may override the fixed AI deny on recovery, shutdown and rollback, a JJ/Atlas decision (15 C5).
7. Audit format and retention (should reuse T011, 13; 15 E12).

Round 2: rulings applied A1, A2, A3, A4, A5, A6, A8, A9, A10, A11, A12, D4, D7, D8
