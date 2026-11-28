<!-- SPDX-License-Identifier: MIT -->
# ax update policy

Status: draft, phase 1 spec for T012. Owner: L12-W07.
Source: CEO directive Q91 (docs/DECISIONS.md): component updates with service restarts first, live kernel patching later, never force updates or reboots, preserve configuration, pins and recovery snapshots. Also docs/PHILOSOPHY.md ("No forced updates and no forced reboots", "No silently overwritten configurations").

Related specs (owned by siblings, referenced not duplicated): DESIGN.md, FORMAT.md, REPOSITORY.md, TRUST.md, TRANSACTIONS.md, LOGGING.md, CONFIG-SNAPSHOTS.md. Where this file and a sibling disagree, the owning sibling's file wins for its topic and the conflict goes to L12.

## 1. Principles

1. The owner decides. `ax` never installs, upgrades, removes or restarts anything unless the owner (or an administrator-configured policy the owner set) asked for it.
2. No forced updates. No timer, nag screen, repository flag or package can make an update mandatory. An unsupported or old version stays installable and runnable.
3. No forced reboots. An update that is not applied fully until reboot says so, and the system keeps working. `ax` never reboots, never schedules a reboot, never blocks login or shutdown waiting for an update.
4. Nothing is silently overwritten. User configuration, pins and held packages survive every update (see CONFIG-SNAPSHOTS.md).
5. Every update can be undone. A recovery snapshot exists before any change that touches system files (see TRANSACTIONS.md).
6. Everything is logged as JSONL (see LOGGING.md) and the state is readable as plain files.
7. Ordinary updating never depends on AI. No AI component is needed to check, download, apply or roll back an update.

## 2. Update modes

Checking, downloading and applying are separate steps. Defaults are in bold.

| Setting | Values | Meaning |
|---|---|---|
| `check` | **manual**, daily, weekly | When `ax` refreshes repository indexes on its own. `manual` means only on command. Checking never installs. |
| `download` | **manual**, background | Whether new packages are fetched ahead of time into the cache. Downloading never installs. |
| `apply` | **manual** | Applying updates is always an explicit owner action. An administrator may opt in to unattended apply for selected packages (section 7), never as a default. |

### 2.1 Configuration keys

Settings live in `/etc/ax/ax.conf`: `key = value` lines, dotted keys, no INI sections, `#` full-line comments only, underscores inside keys, comma separated lists. The master schema is DESIGN.md section 5.3; this section only explains the `updates.*` and `unattended.*` keys. Unknown keys are ignored with a warning, absent keys use the defaults.

| Key | Values | Default |
|---|---|---|
| `updates.check` | `manual`, `daily`, `weekly` | `manual` |
| `updates.download` | `manual`, `background` | `manual` |
| `updates.restart` | `ask`, `auto-safe`, `never` | `ask` |
| `updates.restart_safe_services` | comma separated service names (used by `auto-safe`) | empty |
| `updates.protected_services` | comma separated service names, added to the built-in critical set | empty |
| `updates.keep_kernels` | integer, previous kernels kept (open question 5) | `2` |
| `updates.unattended` | bool, enables unattended apply (section 7), needs the `unattended.*` keys | `false` |
| `unattended.select` | `security`, `repo:<name>`, `pkg:<name>`, comma separated | `security` |
| `unattended.restart` | `never`, `auto-safe` | `never` |

Per-user overrides are not defined; these are system policy for the administrator.

Telemetry: update checks contact only the repositories the owner configured. They send no identifiers beyond what the repository protocol requires and follow the telemetry level in PHILOSOPHY.md (level 0 default).

Commands (names are proposals, final CLI is in DESIGN.md):

- `ax update` refreshes indexes only.
- `ax upgrade [pkg...]` applies available updates, all or selected, after showing the plan.
- `ax upgrade --dry-run` prints the plan, changes nothing.
- `ax upgrade --no-restart` applies files but restarts no services (section 4.4).
- `ax pin add|remove|list` keeps a package at a version (rules and file format in CONFIG-SNAPSHOTS.md section 2; this file adds no other hold command). Updates respect holds and pins; a plan that would break one fails with an explanation instead of overriding it.

## 3. Update plan

Before any change, `ax upgrade` shows a plan the owner confirms (or `--yes` for scripts):

- packages to upgrade, old and new version, source repo and channel (stable or dev);
- dependency changes, new and removed packages;
- configuration files that will need a merge;
- services that will be restarted, and which will only be flagged (section 4);
- anything that stays pending until reboot or logout (section 5);
- the recovery snapshot that will be taken.

The plan is also written to the log. Declining applies nothing.

Security fixes are marked in repository metadata so the plan can sort them first. They get no special power: they are never applied without the owner's confirmation or opt-in policy.

## 4. Restarting affected services

Goal: a package update takes effect without rebooting, with the smallest possible disturbance.

### 4.1 What is affected

A service is affected by a transaction when any of these hold:

1. The package ships the service's executable or its unit/service definition.
2. The service has a loaded shared library, plugin or interpreter that the transaction replaced or removed. `ax` finds these by inspecting running processes (open and mapped files whose path was replaced) after files are installed. On Axiovarn, process state is exposed as files, so this needs no special kernel interface beyond reading `/proc`-style process information once that exists. Until it exists, `ax` falls back to the package's declared `restart` hints.
3. The package lists the service in its AXINFO `Services` field (FORMAT.md). Package authors use this for cases process inspection cannot see.

The set is computed by `ax`, shown in the plan, and logged. Packages cannot hide a restart from the plan.

### 4.2 Restart actions

Per affected service, the action is one of:

- `reload`: send the service's documented reload request, no process replacement. Used only when the service manager reports reload support and the owner policy allows it.
- `restart`: stop, then start, via the init/service manager interface.
- `defer`: do not touch it now; record it as pending (section 5).
- `skip`: owner explicitly chose not to restart.

The service manager interface is abstract in this spec because init (`prominit`, to be renamed) is still being designed. `ax` needs only: list services, report the packages and files a running service uses, reload, restart, and report health. Anything that supports those four calls works.

### 4.3 Default behavior

Default (`updates.restart = ask`): after files are installed, `ax` lists affected services and asks the owner per service or for all. A service is never restarted without that answer. Configurable per package class by the owner:

| Policy | Behavior |
|---|---|
| `ask` (default) | Prompt with the list, default answer is "not now". |
| `auto-safe` | Restart services that the owner listed in `updates.restart_safe_services` (a configuration list, not a package claim); ask for the rest. |
| `never` | Never restart; always defer and flag. |

Critical services are never restarted automatically under any policy, even `auto-safe`: the init/service manager, the display server or session manager while a user session is active, the login/session services, the filesystem and network services the running `ax` itself depends on, and anything the owner lists in `updates.protected_services`. They are flagged as pending and the owner restarts them when ready. A protected service may be restarted by explicit owner command only.

### 4.4 Ordering and failure

1. Services are restarted in dependency order (dependents first stopped, then started in reverse).
2. After each restart `ax` checks health through the service manager, with a timeout.
3. If a service fails to come back, `ax` stops restarting further services, reports exactly which one failed with its log excerpt, and offers: retry, roll back the transaction to the snapshot (TRANSACTIONS.md), or leave as is. It never rolls back on its own without the owner choosing, except for the automatic rollback TRANSACTIONS.md defines for a failed file install, which is about package state and not about services.
4. A failure to restart is logged and does not mark the transaction as failed if the files installed correctly; the service is marked `stale`.

`--no-restart` installs files, restarts nothing, and marks every affected service `stale`.

## 5. Pending state ("needs restart")

Anything not fully applied is recorded in a plain, inspectable file, `/var/lib/ax/pending/` (one small JSON file per item, named `<kind>-<name>.json` with kind `service`, `session` or `reboot`). The exact fields (`v`, `kind`, `name`, `pkg`, `ver`, `txn`, `reason`, `ts`, `action_taken`), atomic writing and the `pending.set` / `pending.clear` log events are defined in TRANSACTIONS.md, which owns the format. The files are a rebuildable cache for `ax pending` and `ax status`, never a gate, and are not part of the snapshot:

- stale services (running old code, with the package and reason);
- sessions needing logout (for example a desktop session using replaced libraries);
- kernel or initramfs updates, and packages with AXINFO `Requires-Reboot: yes` (section 6).

`ax status` and `ax pending` list them. The login shell may show a single quiet line such as "3 services use old files: ax pending". It is informational only, never modal, never repeated more often than once per login, and can be turned off.

Logging: state changes use the events defined in LOGGING.md: `service.restart` (`result` ok, failed, skipped or deferred; a failed restart leaves the item stale in pending state) and `pending.set` / `pending.clear` with `kind` and `reason`. This file defines no further events.

Pending items clear when the service restarts, the session ends, or the machine boots into the new kernel. `ax` re-detects stale processes on demand, so the list stays true even if the owner restarted things by hand.

## 6. Kernel, boot files and reboots

- A kernel package install places the new kernel and modules beside the running one, never over it. The running kernel keeps working until the next boot. Module sets are versioned by kernel version so loading modules for the running kernel still works after an update.
- The boot loader entry for the previous kernel is kept (at least the last working one, configurable), so a bad kernel is recoverable from the boot menu.
- `ax` records "new kernel installed, running kernel is older" as a pending item (section 5, kind `reboot`). It does not reboot, ask to reboot at logout, or hold up shutdown.
- Boot loader and firmware-adjacent writes (ESP files, boot configuration) follow the installer safety rules: written only to the Axiovarn system's own boot files, never to another operating system's partition, and always with a snapshot or backup of the previous file.
- Initramfs or boot image regeneration happens in the transaction and is part of the snapshot.

## 7. Unattended updates (opt in only)

An administrator may enable unattended apply in `/etc/ax/` configuration for a selected set (`unattended.select`, for example a named repo and channel, or security-marked packages only). Rules when enabled:

- never enabled by default or by a package, repository or installer without an explicit owner choice;
- same snapshot, logging and restart policy as interactive updates, with `unattended.restart = never` or `auto-safe` only (`ask` is meaningless without a user);
- holds, pins and protected services are honored;
- never reboots, never touches the kernel unless explicitly listed;
- stops at the first failure and leaves the system in the pre-update snapshot state or a clean pending state, and logs why;
- can be disabled with one command, and its schedule and scope are plain files.

## 8. Channels and updates

Stable and dev channels are defined in REPOSITORY.md. Update policy only adds:

- Switching channel is an explicit owner action and shows a plan like any upgrade, including downgrades if the dev channel is left.
- A downgrade is permitted but flagged in the plan, with any data/config format risk the package metadata declares.
- Mixing channels per package is allowed through pins and the dependency resolver's rules, not through silent fallbacks.

## 9. Failure, recovery and rollback

- A snapshot is taken before the first change in an upgrade transaction and kept until the owner prunes it (retention policy lives in CONFIG-SNAPSHOTS.md).
- `ax rollback` restores the pre-update package state and configuration from the snapshot, then re-runs the same affected-service logic for the files it changed, with the same ask/defer rules.
- Interrupted updates (power loss, killed process) are detected at the next `ax` run or boot via the transaction journal and either completed or rolled back per TRANSACTIONS.md. The system must still boot after an interruption; this is a requirement on the transaction design, tested with injected kills (SIGKILL, never core-dumping signals) in the host tests.
- Network failure during check or download changes nothing on disk beyond the cache.

## 10. Live kernel patching (later phase)

Not part of the first implementation. This section fixes the direction so earlier decisions do not block it.

Goals: apply selected kernel fixes to the running kernel without reboot, owner-controlled, reversible, auditable.

Requirements for the later design:

1. Patches are separate signed packages (TRUST.md rules apply), version-bound to an exact kernel build, never applied to a kernel they were not built for.
2. Opt in. Disabled by default. Applying a patch needs the same owner confirmation as any update, or the unattended policy from section 7.
3. Reversible where technically possible; the log records exactly which patches are active, and `ax pending` still lists the kernel update that will fold them in at the next boot.
4. Safe-point application: the kernel must be able to prove no task is executing in the function being replaced (or use a consistency model, such as per-task transition, that guarantees it) before switching.
5. Needs kernel support first: function-redirection hooks, a patch loader with symbol and build-id checking, and a way to list active patches as files. These are kernel roadmap items (see ROADMAP.md), not `ax` work, and `ax` only learns to ship and query them once they exist.
6. A failed or stuck patch transition is abandoned cleanly and reported; it never leaves the kernel half-patched and never forces a reboot.
7. Reboot into a kernel with the fixes built in supersedes live patches; stale patches are removed from the package state at that point.

Before this phase, the kernel update flow of section 6 is the only way kernel fixes reach a running system.

## 11. Non-goals

- Forcing, scheduling or hinting at reboots.
- Automatic updates by default.
- Restarting protected or critical services without the owner.
- Update mechanisms that depend on an online account or AI.
- Defining the init system, package archive format, repository layout, or trust model (see their files).

## 12. Open questions (for L12 / siblings)

1. Resolved: pending files live in `/var/lib/ax/pending/`, format owned by TRANSACTIONS.md (W05, 00552751).
2. Resolved: FORMAT.md provides `Services` and `Requires-Reboot`; no `restart`/`reload`/`restart-safe` package fields are needed.
3. Name and final interface of the init/service manager (currently `prominit`, to be renamed), and whether process-to-file mapping inspection exists early enough for 4.1 item 2.
4. Default `updates.protected_services` list depends on the real service set.
5. Retention of previous kernels (default count).
6. Whether `check = daily/weekly` needs a scheduler component or an owner-configured timer unit.
