<!-- SPDX-License-Identifier: MIT -->
# 08 — AI filesystem: the /ai tree and "AI state as files"

Author: L13-W08. Status: design proposal, no code. Labels: DECIDED (JJ/docs, L13 rulings), PROPOSED (mine), UNVERIFIED. This section owns the canonical layout; 02, 03, 04, 05, 06, 09, 11, 12, 14 reference it (rulings A5, 15-review).

## Fixed inputs
- DECIDED: `/ai` exists in the combined layout; AI state, config, hardware and services are exposed as files (ARCHITECTURE.md).
- DECIDED: modes disabled / assistant / integrated / autonomous. Disabling never impairs ordinary OS functions. Inference need not be in the kernel. Human-controlled recovery and shutdown are outside any AI's authority. Telemetry level 0 is default and is an OS setting (A6).
- DECIDED (PHILOSOPHY.md): everything customizable, no silent config overwrites, administrator can always uninstall.
- DECIDED (L13 ruling, 13 wins): `/ai` is plain files and directories populated by `aimoded` and `aid`. No kernel AI node, flag or hook; mode and kill are userspace (13, A10).

## Principle
PROPOSED: `/ai` is the inspectable home of AI runtime state and data; persistent policy lives in `/etc/ai/` (A3). Nothing in core needs either. Deleting `/ai` or `/etc/ai` is safe for the base OS, and a missing file means `disabled` (07, 02).

## Canonical layout (DECIDED by ruling A5)
```
/ai/
  mode                  effective mode, READ-ONLY, written only by aimoded
  status/               directory, one small file per fact: mode model active network sensors
  control/stop          kill path: disabled + revoke grants + SIGKILL agents (03 §5, 04 §5)
  tasks/                running/queued agent tasks (03)
  backends/             inference backends (06)
  runtime/              tmpfs, recreated at boot: pid/, per-boot autonomous confirmation,
                        sock -> /run/ai/ (the socket itself is /run/ai/aid.sock)
  models/<name>/<version>/   model packages; active/<role>, local/ (09)
  state/memory/         long-term memory of system agents
  state/audit/          append-only JSONL (format in 11)
  log/                  JSONL service logs, also forwarded to the system log
  cache/                rebuildable: KV caches, embeddings, temp downloads
  config -> /etc/ai     symlink, for discoverability
  users/<name> -> ~/.ai per-user data: memory/ context/<app>/ (per-user mode and per-app config stay in ~/.config/ai/, see 02)
/etc/ai/                persistent ceiling and policy (root-writable)
  mode                  ceiling mode (human-set)
  ceiling-consent       root-created consent file for autonomous (was autonomous.ack, A4)
  policy.d/             capability policy, one file per agent/tool
  grants/               grants (mandatory expiry in autonomous, 04 §9)
/etc/telemetry/level    NOT under /ai (A6): core owns it, no "AI telemetry"
```
- Daemons: `aimoded` (mode and kill authority, non-AI, always running), `aid` (inference supervisor), `ai-broker` (policy, privileged operations, consent prompts), `ai-audit`. CLI is `aictl`.
- Effective mode = min(cmdline `ai=<mode>`, `/etc/ai/mode` ceiling, user, session, app-or-agent), lowering only, disabled < assistant < integrated < autonomous.
- Per-user data lives in `~/.ai` (so it follows the home, which is also the Users path); the old `/ai/memory/<user>` and `/ai/context/<app>` of 05 are now `~/.ai/memory/` and `~/.ai/context/<app>/`.

## Disabled state
In `disabled`, `/ai/mode` and `/ai/status/mode` exist with value `disabled`, written by `aimoded`. All other `/ai` content is dormant data. No AI process and no socket exist; `ai-audit` is not started, and the mode change is logged by `aimoded` to the system log (D8). `/ai` entirely absent only means build-time-off or Minimal/Legacy (02, 07).

## Permissions
- PROPOSED: AI daemons run as unprivileged service users (never root) except `aimoded`/`ai-broker` privileged fixed operations (04 §7). Agents act for a user only through a grant plus that user's own permission; the broker takes the stricter (A9).
- `/etc/ai`: root-writable, world-readable, no secrets. `/ai/state`, `/ai/runtime`: service-owned 0750, group `ai` for admin read. `state/audit`: append-only for the service. `~/.ai`: 0700 owner; system agents cannot read it without an explicit user grant.
- PROPOSED: keys for optional remote backends live in a 0600 secret store, not in `/etc/ai` or logs. UNVERIFIED: which store.
- DECIDED-derived: no file under `/ai` or `/etc/ai` gates shutdown, recovery, console login or sudo; AI principals have no such capability, and recovery does not need `/ai`. Recovery may show the audit log only as an optional plain-file viewer that tolerates a missing or corrupt `/ai` (D4).
- DECIDED (PHILOSOPHY): on package update, conflicting `/etc/ai` files keep the user's version and the new one is stored beside it; never silently overwritten.

## Mode, kill and reboot
- `aictl stop` and `/ai/control/stop` are the kill path and set the effective value to `disabled` until a human raises it (A4). An ordinary lowering to `disabled` is the graceful path (03).
- Reboot does not rewrite `/etc/ai/mode`. Autonomous is capped at `integrated` until a per-boot confirmation (a file under `/ai/runtime/`, not persisted). `ceiling-consent` is separate from it. Expiry and failure drop the agent to `integrated`; `disabled` only after bounded restarts (06, 07).
- Mode changes are logged to the system log (and to `state/audit` when `ai-audit` runs).

## Snapshots (A12)
- DECIDED: automatic snapshots and recovery exist.
- PROPOSED: `/etc/ai` is snapshotted. `state/memory` and `~/.ai/memory` are snapshotted but flagged as data: a rollback asks rather than silently reverting. `cache/`, `runtime/` and model weights are excluded (weights are re-obtainable via manifest hash). `state/audit` is never rolled back; the chain head is anchored into each snapshot and AI-made snapshots are labelled `ai:<action_id>` (11).
- After any rollback, behave like a boot: effective mode = min(restored ceiling, pre-rollback effective), autonomous capped at `integrated`, all grants suspended until a human re-confirms, so rollback cannot raise AI authority or revive revoked grants.
- UNVERIFIED: if the root filesystem supports subvolumes, make `models/`, `cache/`, `state/` and user dirs separate ones.

## What is safe to delete
| Path | Delete? | Effect |
|---|---|---|
| `cache/`, `runtime/` | Yes, anytime | Rebuilt; first query slower |
| `log/` | Yes | Lose diagnostics |
| `models/<name>/<version>` | Yes | Model unavailable until reinstalled |
| `state/memory`, `~/.ai/memory` | User's choice | Assistant forgets; irreversible, confirm |
| `state/audit` | Not advised | Loses action history; admin-only, logged |
| `/etc/ai` | Yes | Defaults: `disabled`, no grants |
| `ax remove ai` | Yes | Removes `aimoded`, `aid`, `ai-broker`, `ai-audit` and offers to delete `/ai` and `/etc/ai` data |
| whole `/ai` | Yes | OS runs normally, AI absent |

## Alternatives rejected
- Scattering runtime state in `/var/lib/ai`: hurts "AI state as files" discoverability and one-folder removal. Only persistent policy goes to `/etc/ai`.
- A database as the primary memory interface: opaque; a derived index in `cache/` is allowed.
- Per-user data only under `/ai`: ties it to the system volume, complicates home migration.
- Rollback restoring memory, audit and grants wholesale: loses user data, audit integrity and the human's revocations.

## Open questions
1. Memory format (JSONL vs Markdown) — with the memory section (05). [L13]
2. Root reading user AI memory (C3: PROPOSED yes by explicit audited command only) and grants letting system agents read it. [C]
3. Model storage: shared vs per-user, dedup, quota (09). [L13]
4. Snapshot granularity depends on the root filesystem. [L13]
5. Remote forwarding of audit (opt-in; telemetry rules apply). [C]
6. Service user and group names. [L13]
7. Plain `/ai` directory vs `/run/ai` plus symlinks, with L07 (06 Q1). [L13]

Round 2: rulings applied A3, A4, A5, A6, A9, A10, A12, D4, D8
