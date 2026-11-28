<!-- SPDX-License-Identifier: MIT -->
# AI subsystem 12: user controls

Labels: DECIDED (JJ/docs), PROPOSED (this section), UNVERIFIED. Design only, no code.

## Fixed inputs
- DECIDED: modes are `disabled`, `assistant`, `integrated`, `autonomous` (Decision 65).
- DECIDED: disabling AI never impairs ordinary OS functions; inference need not be in the kernel.
- DECIDED: telemetry is opt in, level 0 by default. No forced AI, no mandatory accounts (PHILOSOPHY.md).
- DECIDED: human-controlled recovery and shutdown are outside any AI's authority.
- DECIDED: AI state is exposed as files under `/ai`. Canonical names per 15-review A1-A8: CLI `aictl`, boot parameter `ai=<mode>`, daemons `aimoded`, `aid`, `ai-broker`, `ai-audit`.

## 1. Mode model
- PROPOSED: one system-wide ceiling plus optional per-user, per-session and per-app lowering. Effective mode = min(cmdline, ceiling, user, session, app-or-agent), lowering only, ordered disabled < assistant < integrated < autonomous (A3, per 02 and 03).
- PROPOSED: the persistent ceiling is a plain file, `/etc/ai/mode` (values `disabled|assistant|integrated|autonomous`). Per-user: `~/.config/ai/mode`. Per-app: `~/.config/ai/apps/<app-id>`. `/ai/mode` is the read-only effective value written only by `aimoded`; GUI and CLI write the config files (via `aictl`), never `/ai/mode`. A missing file means `disabled`.
- PROPOSED meaning for users: `disabled` = no AI process runs, no model is loaded. `assistant` = acts only when asked, in a visible window. `integrated` = AI features inside apps and the shell, still user-initiated or user-approved per action. `autonomous` = may act on its own within granted capabilities and a visible budget.
- Rejected: a single global on/off only (too coarse); app-level settings that can exceed the system ceiling (breaks admin control).

## 2. First run
- PROPOSED: the first-run step shows an AI choice. The installer's separate question is whether to install the AI packages (07); the AI edition pre-selects that group but never changes the mode default (A7). The preselected and focused choice is `disabled`. Choosing any other mode is an explicit click or keypress; there is no "Next" that implies consent. In the AI edition `assistant` may be listed first but is still an explicit choice. Skipping the step, or unattended install with no setting, yields `disabled`. The step is skippable, makes no network call and downloads nothing.
- PROPOSED: the step states plainly: no data leaves the machine unless the user enables a remote option, telemetry stays at level 0, and the setting can be changed later.
- PROPOSED: model download is never part of first run. Enabling a mode with no local model present offers choices (import a file, pick from a repository, cancel); nothing downloads without a confirmed action.
- Rejected: opt-out defaults, a "recommended: enable" preselection, a mandatory sign-in.

## 3. Status indicators
- PROPOSED: in `assistant` or above, a persistent indicator shows mode, whether a model is loaded, and whether the AI is currently acting. It is a separate optional client (panel widget, console status line) that reads `/ai/status/` and treats a missing or unreadable file as "AI off" without blocking; it is not code in the compositor or console driver, and is never on the boot or login path (D2). Clicking it opens the AI control panel.
- PROPOSED: a distinct state when the AI is using the network, the microphone, camera or screen contents. Apps and themes cannot hide these. Whether the owner may remove the indicator while AI is active is an open question for JJ (it conflicts with "everything is customizable"; see Q4).
- PROPOSED: the data is the directory `/ai/status/` (one file per fact: `mode`, `model`, `active`, `network`, `sensors`), so scripts and other desktops can render it.
- PROPOSED: in `disabled` no indicator is needed; the panel may show an optional "AI off" entry the owner can hide.

## 4. Consent prompts
- PROPOSED: consent is requested per capability grant, not per mode. A prompt names the requesting component, the capability (read path X, run command, network host, access mic), scope, and duration (once, this session, always).
- PROPOSED: the default button is Deny. Grants live in `/etc/ai/grants/` and can be revoked there or in the panel. In `assistant` and `integrated` a grant may be once, session or always; "always" is an explicit choice.
- PROPOSED (A8): `ai-broker`, the non-AI permission broker, owns consent prompts, grant creation/renewal and raise-mode confirmations. It builds prompt text from structured call parameters and shows it through the same trusted surface as graphical elevation (a tty-level secure prompt on text consoles). Raising out of `disabled`, when only `aimoded` runs, is prompted by `aimoded` through the same surface (02). The model, `aid`, the requesting app and the executor never render it. UNVERIFIED: isolation from synthetic input under Wayland; goes to the desktop team via L13.
- PROPOSED: in `autonomous`, prompts are replaced by pre-approved grants plus a budget. Every autonomous grant has a mandatory expiry (default 1 hour, UI maximum 30 days, no auto-renewal, per 04 §9); expiry drops the agent to `integrated`. After reboot or rollback autonomous is capped at `integrated` and grants stay suspended until a human re-confirms (A4, A12). Exceeding the budget stops the AI and notifies the user. Destructive actions (delete, overwrite, install, change system config) always ask unless the user explicitly grants otherwise per scope.
- DECIDED: shutdown, reboot, recovery entry and snapshot rollback are never grantable to an AI. The panel does not offer them.

## 5. Kill switch and recovery
- PROPOSED: a "Stop AI now" control is always reachable: panel button, `aictl stop`, a configurable hotkey (the generic secure-attention action, per 13), and the boot parameter `ai=<mode>`, where `ai=off` is an alias for `ai=disabled` and only lowers the ceiling for that boot. Recovery boot implies `ai=disabled`. Stop follows the immediate kill path of 03 §5: mode set to `disabled`, grants revoked, processes killed. Shutdown, reboot and recovery never wait on AI.
- PROPOSED: AI-made changes are tagged in the snapshot/log system so the user can list and undo them. The user-facing view is "what did the AI do", sourced from `ai-audit` records (11). UNVERIFIED: depends on the snapshot label API.

## 6. Per-app opt in/out
- PROPOSED: apps declare AI features in their manifest. Default for every app is no AI access. The user can set an app to `inherit`, `off` or a specific lower mode. An app cannot detect more than its own effective mode.
- PROPOSED: the panel lists all apps with AI access, their grants, and last activity. Bulk "revoke all" exists.
- Rejected: apps enabling themselves on install, or prompting repeatedly after a denial (a denial is remembered until the user changes it).

## 7. CLI equivalents (names PROPOSED; every GUI control has one)
- `aictl mode [get|set <mode>] [--user|--app <id>|--system]`
- `aictl status`, `aictl stop`
- `aictl grants [list|revoke <id>|revoke --all]`
- `aictl apps [list|allow <id>|deny <id>]`
- `aictl log [--since]`, `aictl history|verify|undo` (11)
- Output is plain text with `--json` for scripts. System scope needs normal admin privilege (sudo); no extra restriction beyond that, per PHILOSOPHY.md.  `ax` is for packages only; `ai-ask` is a client helper, not a control.

## 8. Accessibility
- PROPOSED: all indicators and prompts are available to screen readers, keyboard-only use, high contrast, and large text; no consent flow relies on color, hover or timing alone. Prompts do not time out into approval, only into denial.
- PROPOSED: console and serial text modes get the same controls via the CLI and a text status line.
- PROPOSED: AI features themselves (voice, descriptions) are optional extras; accessibility of the base OS never depends on AI.

## 9. Telemetry
- DECIDED: opt in, level 0 default. PROPOSED (A6): there is no AI telemetry switch. The telemetry level is an OS setting at `/etc/telemetry/level`, independent of AI mode; the panel may link to it but does not own it. Prompts, context and memory are never telemetry payload (05 §1).

## Open questions
1. [L13] May an admin lock a user at `disabled` on shared machines? PROPOSED yes, via `/etc/ai/policy.d/`.
2. [A8] Isolation of the trusted prompt from synthetic input under Wayland (desktop team, UNVERIFIED).
3. [A5] Sensor indicator enforcement when apps hold raw device access (12 Q4, JJ/Atlas, section C).
4. [JJ] Whether the AI indicator may be non-removable while AI is active, given PHILOSOPHY.md customizability (section B, C).
5. [JJ/Atlas] Remote/cloud model option: allowed at all, and its consent text. Not decided here.

Round 2: rulings applied A1, A2, A3, A5, A6, A7, A8, D2 and the autonomous grant expiry (A4)
