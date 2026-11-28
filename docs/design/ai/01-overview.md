<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 01: overview (T028, L13-W01)

Design only. Labels: DECIDED (JJ or docs), PROPOSED (this design), UNVERIFIED (needs checking). Nothing here was built or measured. Section numbers 02 to 15 refer to the files in this directory; 15 holds the review rulings.

## Goals
1. DECIDED: AI is a fundamental but fully toggleable subsystem (Decision 65).
2. DECIDED: four modes: `disabled`, `assistant`, `integrated`, `autonomous`.
3. DECIDED: ordinary computing never depends on AI. Disabling it impairs no ordinary OS function.
4. DECIDED: AI state, config and models are exposed as files under `/ai`.
5. PROPOSED: local first. Inference runs on the owner's machine with no account and no network required.
6. PROPOSED: every AI action is attributable, logged (structured JSONL, section 11) and revocable by the owner.

## Non-goals
- DECIDED: no forced AI integration, no ads, no mandatory telemetry (level 0 default, set in `/etc/telemetry/level`, not in `/ai`; there is no separate "AI telemetry").
- DECIDED: AI has no authority over recovery or shutdown (section 13 makes this a fixed capability deny).
- PROPOSED: no AI feature in the kernel (section 13), and no model training in v1.
- PROPOSED: no cloud service required. Remote inference, if allowed at all, is off until the owner configures an endpoint (open question 1).

## Principles
- P1 (DECIDED): the owner decides. Mode changes are human-initiated and need no reboot.
- P2 (PROPOSED): least privilege. AI principals get ordinary generic capabilities, never a back door (13).
- P3 (PROPOSED): fail closed. If the AI stack crashes or is disabled, the OS keeps running and agents lose their authority.
- P4 (PROPOSED): no hidden state. What the AI knows, did or may do is readable as files.
- P5 (PROPOSED): AI is an ordinary set of programs, so the normal audit, sandbox and uninstall rules apply (07).

## Modes (PROPOSED; authoritative text is section 03)
The ceiling is set at boot by `ai=<mode>` (`ai=off` is an alias for `disabled`) and persistently in `/etc/ai/`. `/ai/mode` is the read-only effective value written by `aimoded`. Effective mode is the lowest of system ceiling, user setting and agent grant. Default is `disabled` until a person opts in (A7).

| Mode | Runtime | May see | May act on the system |
|---|---|---|---|
| disabled | no AI process except `aimoded`; no model loaded | nothing | no |
| assistant | on demand, unloads when idle | only what the user hands it per request | no side effects; the user performs the action |
| integrated | resident | data via capabilities the user scoped | through granted capabilities; irreversible actions need confirmation (tier T2) |
| autonomous | resident | standing grant list, still capability-bound | within named, time-limited grants and budgets, interruptible; drops to integrated on reboot until re-confirmed |

Tool calls are policy-checked by tier (T0 auto, T1 notify, T2 confirm, T3 forbidden, section 04); the model never decides the tier. Alternatives rejected: a single on/off switch (too coarse); per-app toggles only (no global kill switch).

## Glossary
- **`aimoded`**: mode and kill authority. Non-AI, no model, always running, writes `/ai/mode`, logs mode changes to the system log.
- **`aid`**: inference supervisor. Loads models, serves local clients on `/run/ai/aid.sock`, has no policy of its own, does not execute tool calls (06).
- **`ai-broker`**: policy engine plus a fixed set of privileged operations. Owns consent prompts, grant creation and renewal, and raise-mode confirmations. Checks the invoking user's capability and the agent's grant and takes the stricter. Tool calls go agent -> `aid` returns a proposal -> `ai-broker` checks and runs or prompts (04, 10).
- **`ai-audit`**: writer of the AI action log (11). Not started in `disabled`.
- **`aictl`**: the single control CLI (`mode`, `status`, `stop`, `grants`, `log`, `history`, `verify`, `undo`). `ai-ask` is a separate client helper; `ax` is the package manager only.
- **Model**: weights plus manifest under `/ai/models/<name>/<version>/` (09).
- **Agent**: a program acting for the owner through the AI daemons as its own unprivileged principal with explicit grants.
- **Capability**: a fine grained privilege token (DECIDED privilege mechanism).
- **Kill switch**: human-only action (`aictl stop`, `/ai/control/stop`, a secure-attention key chord) that sets `disabled`, revokes all grants and kills agent process trees, working even if `aid` is hung.
- **Human-controlled recovery**: snapshot rollback and shutdown paths that no AI principal can invoke, block or alter.

## Component map (PROPOSED, per sections 13 and 15 A9/A10)
The kernel has no AI feature, no mode flag and no AI audit hook. Everything AI-specific is userspace.

| Component | Where | Notes |
|---|---|---|
| `/ai` tree | plain directory of ordinary files, populated by `aimoded` and `aid` (or `/run/ai` plus symlink, 06 fallback) | layout owned by 08: `mode`, `status/`, `control/stop`, `tasks/`, `runtime/`, `backends/`, `models/`, `state/{memory,audit}/`, `log/`, `cache/`, `users/<name>` -> `~/.ai` |
| Ceiling, policy, grants | `/etc/ai/` and `/etc/ai/grants/` | root-owned; telemetry level is `/etc/telemetry/level` |
| Mode and kill switch | userspace: `aimoded`, `aictl` | act through generic capabilities and signals; the key chord is a generic secure-attention action configured by init |
| Capability checks | kernel, generic | the kernel sees only capabilities, never modes |
| Audit events | generic T011 kernel log and denial events | AI action log itself is userspace (`ai-audit`) |
| Inference runtime | userspace `aid` | crash isolation, replaceable, CPU baseline, accelerators via the ordinary driver model (13) |
| Policy, consent prompts | userspace `ai-broker` | displayed by the generic elevation surface, not an AI-specific compositor feature (A8) |
| Model manager | userspace, packaged via `ax` | model packages are data only (09) |
| Assistant front ends, status indicator | optional userspace clients | must treat a missing `/ai` as "AI off" without blocking (D2) |
| Recovery, shutdown, snapshot rollback | core, outside the AI subsystem | no AI interface; must work if `/ai` is missing (07, D4, D7) |

Alternative rejected: AI code, a mode flag or an `/ai` VFS node in the kernel. It enlarges ring 0, freezes guesses into the syscall ABI and runs with AI disabled (13).

## Open questions (decisions for JJ or Atlas, via L13; see 15 section C)
1. Remote inference: allowed at all, and default? (C1; proposed: allowed, off, explicit per-endpoint opt-in.)
2. May the AI edition default to `assistant`, or must it ask first? (C6)
3. May the owner override the fixed AI deny on recovery, shutdown and rollback? (C5)
4. Does `autonomous` ship in 1.0? (C10)
5. Model licensing and what repositories may host (C8).
6. UNVERIFIED: which resource limits the scheduler can enforce for AI groups (13: rlimits plus `aid` watchdog first).

Round 2: rulings applied A2, A3, A5, A6, A7, A8, A9, A10, A11, D2, D4, D8
