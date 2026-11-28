<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 02: the mode toggle

Task T028, section 02, by L13-W02. Design only, no code. Labels: DECIDED (JJ or docs), PROPOSED (this doc, canonical per 15-review), UNVERIFIED. Section numbers refer to 01-15.

## Fixed inputs
- DECIDED: four modes, `disabled`, `assistant`, `integrated`, `autonomous`. Disabling never impairs ordinary OS functions. Inference need not be in the kernel. Telemetry is not an AI setting (see 5).
- DECIDED: human-controlled recovery and shutdown are outside any AI's authority. AI state is exposed as files.
- DECIDED: Q65 resolved as a fully toggleable subsystem. Everything below is PROPOSED.

## 1. Where the mode lives
- PROPOSED: layers, each can only *lower* what the one above allows.
  1. **Boot parameter** `ai=<mode>` (`ai=off` is an accepted alias for `ai=disabled`). Ceiling for that boot only. A recovery or safe boot implies `ai=disabled` (03 §4, 07 R5).
  2. **Ceiling (system-wide):** `/etc/ai/mode`, one word, root only. Policy beside it in `/etc/ai/policy.d/`, grants in `/etc/ai/grants/`. A missing file means `disabled` (08).
  3. **Per-user:** `~/.config/ai/mode`, at or below the ceiling.
  4. **Per-session:** `aictl mode <mode> --session`, until logout or reboot.
  5. **Per-app or per-agent grant** (04, 12): lower only.
- PROPOSED: effective = min(cmdline, ceiling, user, session, app-or-agent), ordered disabled < assistant < integrated < autonomous. `/ai/config` is a symlink to `/etc/ai`.
- PROPOSED: the ceiling file is not rewritten by reboot. Autonomous is capped at integrated each boot until a per-boot confirmation (a runtime file under `/ai/runtime/`, not persisted) exists (03 §4, 04 §9). The same cap and grant suspension apply after any snapshot rollback: effective = min(restored ceiling, pre-rollback effective), grants suspended until a human re-confirms.
- Rejected: user-only setting (shared machines need an admin ceiling). Registry-style binary store (violates "everything is a file").

## 2. Who may change it
- PROPOSED: lowering: any user for their own sessions, no authentication. Raising the ceiling: root with confirmation from the permission broker (08 A8 owner: `ai-broker`), logged. `autonomous` needs root plus a typed phrase, interactive only, never by an AI process; the typed phrase writes `/etc/ai/ceiling-consent` (08) and is separate from the per-boot confirmation above. In `disabled` only `aimoded` runs (07), so a raise out of `disabled` is prompted by `aimoded` through the generic elevation surface; `ai-broker` starts only after the raise is accepted.
- DECIDED (philosophy): no installer, update or package may raise the mode. Package updates touching `/etc/ai/` use the normal merge-and-keep-user-file rule.
- PROPOSED: every change is a structured JSONL event written by `aimoded` to the system log (T011), so it is recorded even in `disabled` (11, 15 D8).

## 3. Enforcement
- PROPOSED: by existing OS mechanisms, not by trusting AI software. The mode is a userspace matter; the kernel has no AI flag (13, 15 A10).
  - `aimoded` (non-AI, always running, no model) owns the effective mode and kill authority, and writes `/ai/mode` and `/ai/status/mode`. It watches `/etc/ai/` and `~/.config/ai/`; this needs a **file-change notification** facility from the kernel (dependency, added to 13's list).
  - Init starts `aid`, `ai-broker`, `ai-audit` only when `aimoded` reports a permitting mode. This is the one permitted core contact with AI config: init evaluates a unit start condition on `/etc/ai/mode` (07 R1 exception, 15 D1).
  - AI services run under a dedicated uid with capabilities derived from the mode: `disabled` = no AI process, no socket; `assistant` = read-only on user-granted files, no write, no exec, network only if granted; `integrated` = a fixed set of user-enabled tools via `ai-broker`; `autonomous` = actions without per-action confirmation inside an admin-defined capability set.
  - Lowering takes the graceful path of 03 §4 (10 s grace, transactional or abortable actions), then grants are revoked.
- DECIDED: an AI process holds no capability for the mode files, recovery or shutdown. PROPOSED: the mode files are root- and `aimoded`-owned and `/ai/mode` is read-only to everyone else, even in `autonomous`.
- PROPOSED **kill switch** (03 §5, 04 §5 and §9): `/ai/control/stop` (owner/root write), `aictl stop`, and a generic secure-attention key chord run by init (not an AI feature; 13 confirms the mechanism is generic, still PROPOSED). Each means disabled + revoke all grants + SIGKILL the agent process trees, **immediately**, with no grace period, working with `aid` hung. The ceiling's effective value stays `disabled` until a human raises it. The bootloader entry `ai=disabled` bypasses the AI stack entirely.
- UNVERIFIED: whether revocation is immediate for already-open file descriptors; needs the capability design.

## 4. Defaults per edition
- PROPOSED: two separate things (15 A7). **Packages:** the installer asks neutrally whether to install the AI group (07 §2); the AI edition preselects it, never silently. **Mode:** the ceiling is `disabled` unless a person picks otherwise at the first-run step (12 §2); unattended or skipped means `disabled`. In the AI edition the first-run step may list `assistant` first, still as an explicit choice.

| Edition | AI packages | Default ceiling |
|---|---|---|
| Desktop, Gaming, Developer, Server | offered, not selected | disabled |
| AI | preselected | disabled (explicit choice at first run) |
| Minimal, Legacy | not shipped | n/a, `/ai` absent |

- PROPOSED: switching editions never changes the mode silently; the ceiling is kept, clamped to what the new edition ships.
- Rejected: `assistant` or `autonomous` as any silent default.

## 5. How it appears as files
- PROPOSED, layout owned by 08 (A5): `/etc/ai/mode` (ceiling), `~/.config/ai/mode` (user), `/ai/mode` (effective, read-only, from `aimoded`), `/ai/status/` (directory, one file per fact; `mode` among them), `/ai/control/stop`, `/ai/log/`. In `disabled`, `/ai/mode` and `/ai/status/mode` read `disabled`; all else under `/ai` is dormant data.
- A reason for the effective value (which layer set it) is a file under `/ai/status/`; name left to 08.
- Telemetry is not here. The level is an OS setting in `/etc/telemetry/level` (15 A6) and no AI mode changes it.
- Writes to `/ai/mode` are rejected; use `aictl mode` or edit the config files with any editor, which `aimoded` picks up. Lowering with nano is enough.

## Alternatives rejected
- Enforcement inside the AI service only: a faulty service could ignore it.
- A kernel-wide AI switch: inference need not be in the kernel, and the kernel gets no AI policy (13).
- A separate `ai-mode` tool: replaced by `aictl` (A2).

## Open questions
1. Per-application mode: owned by 04 and 12 as grants (formula layer 5).
2. Autonomous time limit: 03 and 04 make expiry mandatory and drop to integrated; the exact UI maximum stays with 04.
3. Service accounts and multi-seat: does the per-user layer apply? An admin pin per user (`/etc/ai/users/<name>`) is a JJ/Atlas decision (15 C2).
4. Whether the AI edition may preselect packages and list `assistant` first counts as "no forced AI" (15 C6, JJ/Atlas).
5. Capability and fd revocation timing depends on the capability task (15 E1).

Round 2: rulings applied A1, A2, A3, A4, A5, A6, A7, A9, A10, A12, D1, D8
