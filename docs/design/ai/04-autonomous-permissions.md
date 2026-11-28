<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 04: autonomous-mode permissions (T028, L13-W04)

Labels: DECIDED = from JJ/docs. PROPOSED = this section's proposal (round 2: L13 rulings A1-A12, D1-D10 are canonical). UNVERIFIED = needs checking. Design only; nothing here is implemented or benchmarked.
Cross-references use final numbering: 03 modes, 06 inference service, 08 `/ai` layout, 10 threat model, 11 audit and rollback, 12 user controls, 13 kernel surface, 15 review.

## Scope
Permission model for AI mode `autonomous` (acts without per-action approval). `assistant` and `integrated` use the same machinery with stricter preset grants.

## Fixed constraints
- DECIDED: modes disabled/assistant/integrated/autonomous; disabling never impairs ordinary OS functions; inference need not be in the kernel; telemetry level 0 by default (level lives in `/etc/telemetry/level`, an OS setting, not an AI one).
- DECIDED: human-controlled recovery and shutdown are outside any AI's authority. Privileges are root, sudo, su, file permissions, graphical elevation, fine-grained capabilities.
- DECIDED (PHILOSOPHY): the owner can always change defaults; no forced AI.

## 1. The AI agent is a principal, not root
- PROPOSED: each AI agent runs as its own unprivileged user (e.g. `ai-<name>`), never uid 0, never in sudo/wheel, and holds only granted capabilities. Rejected: running as the invoking user (leaks its full authority) and as root (no containment).
- PROPOSED (A9): components are `aimoded` (mode and kill authority, no model), `aid` (inference supervisor, no policy of its own), `ai-broker` (policy engine, fixed privileged operations, permission prompts, grants) and `ai-audit` (11). Tool calls flow agent -> `aid` returns a proposal -> `ai-broker` checks and runs or prompts. `ai-broker` checks both the invoking user's capability and the agent's grant and takes the stricter.
- PROPOSED (A10): enforcement uses generic kernel capabilities and signals (13); the kernel has no AI mode flag and no AI-specific hook. Only `ai-broker` can issue or renew grants, and only after a human-authenticated step (section 4); the model and `aid` cannot widen a grant.

## 2. Capability scopes
- PROPOSED: a grant is a tuple (agent, scope, resource pattern, tier, budget, expiry). Scopes are coarse verbs over fine-grained capabilities: `fs.read:<path>`, `fs.write:<path>`, `proc.spawn:<binary set>`, `net.connect:<host/port set>`, `pkg.install`, `svc.restart:<unit>`, `ui.input`, `sys.config:<subtree>`.
- PROPOSED: default is deny. Autonomous ships with an empty grant set; the owner picks presets (e.g. "read home", "maintain my packages") and edits freely.
- PROPOSED (A3, A5): grants are plain files in `/etc/ai/grants/` (policy in `/etc/ai/policy.d/`), readable by the owner, written only by `ai-broker` on a human's behalf, listed with `aictl grants`. `/ai/mode` is the read-only effective mode written by `aimoded`. Every grant and use is logged (11).
- PROPOSED: grants are per agent and bounded by the granting user's own permissions.

## 3. Approval tiers
- PROPOSED, per action, evaluated against the grant:
  - T0 auto: read-only within scope. No prompt.
  - T1 notify: reversible writes inside scope, covered by a per-task snapshot (11). Done, then logged and shown.
  - T2 confirm: irreversible or out-of-scope-but-grantable actions (delete outside scratch area, network to a new host, package removal). Blocks until a human approves; times out as deny.
  - T3 forbidden: hard limits (section 6). No approval path exists for the AI.
- PROPOSED: `ai-broker` decides the tier from the action's type and target, never from the model's own claim about risk.
- PROPOSED (per 09, e5e9b858): the `pkg.install` scope does not cover model or trust changes. Installing, switching, updating or removing models, and changing keys, repository trust or license acceptance, are always T2: a per-action owner confirmation from `ai-broker`, never a standing grant, and never lowered to T1 by a destructive-class grant.
- PROPOSED: a destructive class (delete, package removal, network exfiltration of user data) is T2 by default and may drop to T1 only by a named, revocable, time-limited grant for that exact class. Section 6 items never lower.
- Rejected: a single yes/no autonomy switch (too coarse); model-assigned risk levels (the model is the untrusted party).

## 4. Time-boxed grants and approvals
- PROPOSED: every autonomous grant has a mandatory expiry. Default 1 hour, UI maximum 30 days, longer only by explicit owner edit of the grant file, no auto-renewal. (12 may allow no-expiry for assistant and integrated; for autonomous this section wins, per 15 A4.)
- PROPOSED (A8): `ai-broker` is the single owner of T2 prompts, grant creation and renewal, and raise-mode confirmations. It builds prompt text from the real structured call parameters (10), displayed by the same trusted surface the OS uses for graphical elevation (text consoles: a tty-level secure prompt). The model, `aid` and any executor client never render it, and the dialog is outside `ui.input` scope.
- UNVERIFIED: whether that surface is isolated from synthetic input under Wayland (desktop team, via L13).

## 5. Budgets, rate limits, kill switch
- PROPOSED budgets per grant: actions per minute, bytes written, bytes sent over network, processes spawned, CPU/RAM share and model compute time. Exceeding a budget pauses the agent and raises a T2 confirmation.
- PROPOSED (A11): first release enforces CPU/RAM with rlimits plus the `aid` watchdog (06); the other budgets are tracked in `ai-broker` and `aid`, not in the kernel. cgroup-like limits are deferred (13).
- PROPOSED: loop detection: N repeated failing or identical actions in a window pauses the agent.
- PROPOSED kill switch, the immediate path (03 §5): (a) writing `/ai/control/stop` (owner/root); (b) a generic secure-attention key chord that runs an init-configured action (not an AI feature, 13 to confirm; A10); (c) `aictl stop`. Each sets the effective mode to `disabled` until a human raises it, revokes all grants, and SIGKILLs the agent process tree; in-flight changes roll back to the last snapshot if the owner chooses.
- PROPOSED: this path lives in userspace (`aimoded`, `aictl`), uses only signals and capabilities, and works with `aid` dead or hung.
- PROPOSED: an ordinary lowering of the mode, including to `disabled`, is the graceful path of 03 §4 (10 s grace, suspend queued tasks); only the kill switch is immediate.

## 6. Hard limits (T3, not grantable to any AI)
- DECIDED: recovery environment and shutdown/reboot control.
- PROPOSED, same class: disk partitioning and raw block-device writes, bootloader/firmware/secure-boot changes, snapshot deletion or rollback, tampering with the AI audit trail, modifying policy/grant files or the kill switch, disabling logging, creating or altering privileged users/groups, setuid/capability changes on files, loading kernel modules, and any privilege escalation (sudo, su, polkit-style prompts) on its own behalf. Also touching other operating systems' disks.
- PROPOSED: enforced by capability checks with no override flag; only a human doing it directly can perform them. Rejected: allowing them with T2 confirmation (one prompt-injection away from a wiped disk).

## 7. Relation to root, sudo and capabilities
- PROPOSED: root and the owner are never constrained by AI policy; policy bounds AI principals only. `sudo` by a human is unchanged; the AI cannot invoke it, and a request needing privilege becomes a T2 prompt to the human, who then acts as themselves.
- PROPOSED (A9): privileged work goes through `ai-broker`'s fixed operations (e.g. "restart service X"), not a general shell. Rejected: a root shell wrapped in a filter.
- DECIDED (PHILOSOPHY): an administrator can always uninstall or disable the AI subsystem.

## 8. Auditing
- PROPOSED: grants, denials, tier decisions and budget events are logged as JSONL by `ai-audit` (11), append-only for the AI principal. In `disabled`, `ai-audit` is not running and the mode change is logged by `aimoded` into the system log (D8). The audit log is local and never sent anywhere; telemetry is a separate OS setting (A6).

## 9. Joins with 03-modes, boot and rollback
- PROPOSED: grants exist only at or below the effective mode (min of cmdline `ai=<mode>`, ceiling, user, session, agent; A1, A3). Lowering suspends grants, it does not delete them.
- PROPOSED (A4): grant expiry, runtime failure and reboot behave the same: autonomous drops to integrated (graceful path, 03 §4), and the agent drops to `disabled` only after the bounded restart count is exhausted (06). After reboot, autonomous stays capped at integrated and grants stay suspended until a human gives a per-boot confirmation (a runtime file under `/ai/runtime/`, not persisted). A recovery boot starts with `ai=disabled`.
- PROPOSED (A12): after any system rollback, treat it like a boot: effective mode = min(restored ceiling, pre-rollback effective mode), autonomous capped at integrated, all grants suspended until a human re-confirms.

## Open questions
1. Exact capability primitive names, to align with the capability task (13, 14; without it G5 and G6 stay BLOCKED).
2. Trusted input path under Wayland (UNVERIFIED, section 4); the secure-attention key chord (13 to confirm).
3. Default budget numbers: PROPOSED leave unset until real workloads can be measured.
4. Multi-user machines: may an admin pin a user below the ceiling (15 C2)? Grants stay bounded by the granting user's permissions.
5. May the owner override the fixed AI deny on recovery, shutdown and rollback (15 C5)? PROPOSED: no capability exists for AI principals at any setting; a human admin keeps full authority as root. Goes to Archie for JJ/Atlas.
6. Whether `autonomous` ships in 1.0 at all (15 C10; 14 says last, only with G5 and G6 passing).

Round 2: rulings applied A2, A3, A4, A5, A6, A8, A9, A10, A11, A12, D8
