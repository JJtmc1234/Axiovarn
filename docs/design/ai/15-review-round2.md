<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 15, round 2 re-check (T028, L13-W15)

Checked at agent/L13 after round 2 (merge d35aca6f). Method: grep and read of the cited lines; I did not re-read every section end to end. Nothing was run. RESOLVED = the text now matches my PROPOSED fix from 15-review.md. JJ/Atlas items (section C) are unchanged and still open.

## A1 to A12
| Item | Status | Where |
|---|---|---|
| A1 boot param | RESOLVED, `ai=<mode>` with `ai=off` alias everywhere | 01:27, 02:12, 07:26, 12:10, 14:14 |
| A2 CLI names | RESOLVED, `aictl` only; `ai-ask` kept as a client helper | 01:43, 02:15, 11:33-37, 12:47-51; `ai-mode` only as a rejected alternative at 02:57 |
| A3 mode storage and formula | RESOLVED | 02:13-17, 03:13, 08 layout, 12:14 |
| A4 reboot, failure, expiry, kill vs graceful | RESOLVED | 02:18 and :31-33, 03:31 and :43-44, 04:36 and :44-45 and :63, 07:35, 08:53-54, 12:34 |
| A5 paths | RESOLVED, 08's layout is now canonical and 05, 06, 11 follow it (`/ai/state/audit` at 11:20, no stale `/ai/memory` or `/ai/policy`) | 08:15-37 |
| A6 telemetry | RESOLVED, `/etc/telemetry/level`, no AI telemetry | 05:18, 07:30, 08:36, 12:60 |
| A7 defaults and install | RESOLVED, packages and mode are separate | 02:37-42, 07:27, 12:19 |
| A8 consent | RESOLVED, `ai-broker` via the generic elevation surface; isolation from synthetic input stays UNVERIFIED | 03:30, 12:33 |
| A9 component names | RESOLVED, single glossary | 06:14 and :29, 08:38, 10:9 |
| A10 kernel vs 01 | RESOLVED except N1 below | 01:55-57, 13:22-27 |
| A11 cgroup-like limits | RESOLVED, rlimits plus `aid` watchdog | 04:42, 13:21 and :50 (10:44 is only an open question) |
| A12 rollback clamp | RESOLVED | 03:45, 04:64, 08 Snapshots, 11:41, 14 G10 |

## D1 to D10
D1 RESOLVED (07:16 lists the exact permitted contacts). D2 RESOLVED (12:25, indicator is an optional client). D3 RESOLVED (12:33; isolation UNVERIFIED). D4 RESOLVED (07:21, 08 Permissions, 11:42). D5 RESOLVED (07:18). D6 RESOLVED (07:27, 12:19; installer step skippable, no model download). D7 RESOLVED (11:40, snapshot service is core). D8 RESOLVED (07:14, 11:28, 14:9; `ai-audit` not started in `disabled`). D9 no change needed. D10 RESOLVED (07:23, short client timeouts).

## NEW contradictions introduced or left by the edits
- **N1 Kill chord wording.** 03:48 still says "a kernel/input-handled key chord". 02:33, 04:44 and 13:27 now say a generic secure-attention key run by init, not an AI feature, with 13 to confirm. Fix 03:48. (Also confirm 01/02/04 "13 to confirm" is actually closed in 13: it lists the key as PROPOSED, so it is still unconfirmed.)
- **N2 Per-user config has two homes.** 02:14 and :28 and 12:14 use `~/.config/ai/mode` and `~/.config/ai/apps/<app-id>`; 08's layout puts per-user config under `~/.ai/config/` (`users/<name> -> ~/.ai`). `aimoded` watches `~/.config/ai/` (02:28), so the two cannot both be right. PROPOSED: pick `~/.config/ai/` for mode and per-app settings (follows the config convention, easy to watch) and keep `~/.ai/` for memory, context and cache. 08 changes its `config/` line.
- **N3 `ai-broker` in `disabled`.** Raising the ceiling needs a confirmation from `ai-broker` (02:22, 12:33). 07:14 defines only `aimoded` as running in `disabled`, and 08's Permissions section lists `ai-broker` as a privileged daemon without saying when it runs. So raising out of `disabled` has no running component to prompt. PROPOSED: `aimoded` shows the raise confirmation through the generic elevation surface (it is non-AI), and `ai-broker` is started only after the raise. State this in 02 §2 and 08.
- **N4 Typed phrase vs ceiling-consent.** 02:22 still says `autonomous` needs root plus a typed phrase; 08's layout has `/etc/ai/ceiling-consent` (accepted by L13). Neither says the typed phrase creates the file. PROPOSED: the typed-phrase confirmation is what writes `ceiling-consent`; the file is the persisted result, and the per-boot confirmation stays separate.
