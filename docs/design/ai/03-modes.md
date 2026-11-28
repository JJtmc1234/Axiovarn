<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 03: modes (L13-W03, task T028)

Labels: DECIDED (JJ/docs), PROPOSED (this doc), UNVERIFIED. Design only, nothing here is implemented or tested.
Round 2: conforms to the L13 rulings (docs/design/ai/15-review.md A1 to A12). Sections are numbered 01 to 15; 02 is toggle, 04 is autonomous permissions, 08 is the /ai filesystem, 11 is audit and rollback.

## 1. Fixed inputs
- DECIDED: four modes: disabled, assistant, integrated, autonomous (Decision 65).
- DECIDED: disabling AI never impairs ordinary OS functions. Inference need not be in the kernel.
- DECIDED: telemetry level 0 by default. No forced AI integration. AI state is exposed as files under /ai. `/ai` itself is optional: a missing `/etc/ai/mode` means `disabled`.
- DECIDED: human-controlled recovery and shutdown are outside any AI's authority.

## 2. Mode model
- PROPOSED (A3): the persistent system-wide ceiling is `/etc/ai/mode` (root-writable, human-only; policy in `/etc/ai/policy.d/`, grants in `/etc/ai/grants/`). `/ai/mode` is the read-only effective value, written only by `aimoded`; a write to it is rejected. Every other setting can only lower, never raise: effective = min(cmdline `ai=<mode>`, ceiling, user, session, app-or-agent), a user may choose assistant while the ceiling is integrated. `ai=off` is an alias for `ai=disabled` (A1).
- PROPOSED (A7): the ceiling is **disabled** until a person explicitly picks otherwise at the first-run step (02/12); unattended or skipped install means `disabled`. Installing AI packages is a separate, neutral installer question (07). Rationale: PHILOSOPHY (no forced AI). Whether the AI edition may preselect `assistant` is a JJ/Atlas decision, open.
- PROPOSED: modes are strictly ordered by authority: disabled < assistant < integrated < autonomous. Each higher mode includes the lower one's permissions plus more. Every AI action goes through the capability layer; the mode only bounds which capabilities can be granted.

## 3. Semantics

| | disabled | assistant | integrated | autonomous |
|---|---|---|---|---|
| Inference runtime | not running, no model loaded, no GPU/RAM reserved | runs on demand, unloads when idle | resident while enabled | resident |
| May see | nothing | only what the user explicitly hands it per request (selected text, a file, a chosen terminal output) | data via granted capabilities: the user's own files/apps the user scoped, system logs read-only | scope set by a standing grant list, still capability-bound; never other users' data, secrets stores, or raw credentials unless explicitly granted |
| May do | nothing | produce text/suggestions the user copies or confirms; no side effects | act through app/OS integrations with per-action confirmation for anything not reversible; reversible, low-risk actions per a user allowlist | perform granted actions without per-action confirmation, within budgets (rate, scope, time) |
| May initiate | nothing | nothing; responds only to the user | may offer suggestions/notifications unprompted (rate-limited, dismissible), but not act unprompted | may start and schedule tasks on its own within grants |
| Audit | n/a | request log | every action logged | every action logged, plus periodic human-readable digest |

- PROPOSED: in every mode, destructive or irreversible actions (deleting data, partitioning, package removal, changing privileges, network exfiltration of user data) require explicit human confirmation unless a named, revocable, time-limited grant covers that exact class (autonomous only).
- DECIDED (restated): no AI can authorize or block recovery, shutdown, reboot, mode changes, or the kill switch (section 5). Autonomous mode is not allowed to change its own mode, grants, or audit settings.
- PROPOSED: grant details, budgets, tiers and the kill switch are in section 04. Terms used here: tiers T0 auto, T1 notify, T2 confirm, T3 forbidden, decided by a policy engine, never by the model; each AI agent is its own unprivileged principal identified to the kernel; assistant and integrated reuse the same grants with stricter default presets (my table is that preset, not a separate mechanism). "Needs confirmation" means T2, "never permitted" means T3. Grants are per agent and bounded by the granting user's permissions; the ceiling applies on top.
- PROPOSED (A8): the non-AI permission broker owns all T2 prompts, grant creation and renewal, and raise-mode confirmations. The model, `aid` and executor clients never render or answer them.
- PROPOSED (A4): every autonomous grant has a mandatory expiry (04: default 1 h, UI maximum 30 days, no auto-renewal). Expiry, runtime failure and reboot all behave identically: the agent drops to integrated through the graceful path in section 4.

## 4. Transitions and running work
General rule, PROPOSED: transitions are initiated only by a human (root/owner via `aictl mode`, which edits `/etc/ai/mode`, the settings UI, or a console command), never by an AI. Each is logged with who and when.

- **Lowering (e.g. autonomous to assistant, anything to disabled):**
  1. Stop accepting new AI-initiated work immediately.
  2. In-flight actions get a short grace period (PROPOSED default 10 s) to reach a safe point. Each action must declare itself transactional or abortable; a step that cannot be safely interrupted is allowed to finish only if it is already past its commit point, otherwise it is rolled back via the snapshot/undo mechanism.
  3. Queued and scheduled AI tasks are suspended, not deleted; they are listed in `/ai/tasks` with state `suspended` and can be resumed or dropped by the owner. They never run while the effective mode is lower.
  4. To disabled: model is unloaded, runtime process stopped, capability tokens revoked, memory/GPU freed. Conversation history and settings stay on disk as files unless the owner purges them.
  5. Pending confirmation prompts are cancelled.
- **Raising:** requires explicit owner action, and for integrated or autonomous a confirmation screen listing the capabilities that become available. Suspended tasks do not auto-resume; the owner chooses. Autonomous requires a fresh named grant set; capabilities from a previous autonomous session are not remembered silently.
- **Crash or runtime failure (A4):** an autonomous agent drops to integrated, like expiry. Only after the bounded restart count (set by 06/07, UNVERIFIED) is exhausted does that agent drop to disabled. Never upward.
- **Boot (A4):** the ceiling file is never rewritten by reboot. Effective mode is capped at integrated, with grants suspended, until a human gives a per-boot confirmation (a runtime file under `/ai/runtime/`, not persisted; separate from the persistent "ceiling consent" of 08). A recovery or safe boot implies `ai=disabled` (A1).
- **Rollback (A12):** after any snapshot rollback, treat it like a boot: effective = min(restored ceiling, pre-rollback effective mode), autonomous capped at integrated, all grants suspended until a human re-confirms. A rollback must never silently raise the mode or resurrect revoked grants, and it must not wait on `aimoded`.

## 5. Human override (all modes)
- PROPOSED: the kill path is as in 04: `/ai/control/stop`, a generic secure-attention key chord run by init (13; not an AI feature), and `aictl stop`. It sets the effective mode to disabled until a human raises it, revokes all grants and SIGKILLs the agent process trees, immediately (no grace period) and with the inference daemon hung. An ordinary lowering to disabled is the graceful path in section 4. If an agent is still unresponsive after the grace period, a lowering escalates to the kill path (A4).
- DECIDED: shutdown and recovery are never gated by AI.

## 6. Alternatives rejected
- Mode as a per-app flag only (no system ceiling): rejected, makes "disabled means disabled" hard to guarantee or audit.
- AI may request or perform its own escalation with user approval prompts: rejected for autonomous, because prompt fatigue turns it into a rubber stamp. It can only ask via a notification; the human changes the mode.
- Default integrated: rejected, conflicts with no forced AI.
- Deleting queued tasks on downgrade: rejected, loses the owner's work; suspend is safer.

## 7. Open questions
1. Exact grace period and the per-action "abortable/transactional" contract: needs a capability task that does not exist yet (UNVERIFIED).
2. Should assistant-mode "see" include screen capture on user request, and what indicator is shown? (JJ/Atlas)
3. Where the kill path binds on headless and serial consoles. (L13)
4. Whether the AI edition may preselect `assistant` at first run (A7). (JJ/Atlas)

Round 2: rulings applied A1, A3, A4, A7, A8, A12 (A5 paths: /ai/mode, /ai/control/stop, /ai/tasks, /ai/runtime, /etc/ai).
