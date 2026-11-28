<!-- SPDX-License-Identifier: MIT -->
# T040 AI subsystem phase 0 (spec, L13)

Implements the smallest slice of docs/design/ai (T028): toggle config, an `axai` service skeleton, `aictl`, the model store layout, and tests proving the OS works with AI off. Userspace only. No kernel dependency, no network calls, no downloaded models, no inference, no real model files. Autonomous mode is NOT implemented in phase 0 (needs the capability task T030); a configured `autonomous` is capped at `integrated`.

Evidence labels: every test here is HOST-TESTED (run on the host with a scratch `--root`), never run inside Axiovarn or QEMU. Say so in test output and docs.

## Layout (all under userspace/ai/)
- include/aicfg.h (L13, fixed API, do not change without telling L13)
- src/aicfg.c: mode parsing and effective-mode logic (W01)
- src/axai.c: service skeleton (W02)
- src/aictl.c: control tool (W03)
- src/store.c + include/aistore.h: model store layout (W04)
- tests/: host tests, one file per owner (see below)
- Makefile: standalone `make -C userspace/ai all test clean`, builds into userspace/ai/build (W06). Compiler: `cc -std=c11 -Wall -Wextra -Werror`. No libraries beyond libc.

## Root-relative paths
Every path is under `--root DIR` (default `/`). Tests always use a temp dir under $TMPDIR, never `/`.
- ceiling: DIR/etc/ai/mode (one word + newline; missing, empty or invalid means `disabled`, fail closed)
- user layer: file given by `--user-config F` (e.g. DIR/home/u/.config/ai/mode); missing means no limit
- cmdline layer: file given by `--cmdline-file F` (contents like /proc/cmdline); token `ai=<mode>`; `ai=off` is an alias for `ai=disabled`; absent means no limit; invalid value means `disabled`
- effective mode written by axai only: DIR/ai/mode (0444), DIR/ai/status/mode, DIR/ai/status/state (`running` or `stopped`)
- pid file: DIR/ai/runtime/axai.pid
- telemetry is NOT here (it is /etc/telemetry/level, an OS setting)

## Semantics (from docs/design/ai/02, 03, 07)
- Order: disabled < assistant < integrated < autonomous.
- effective = min of the layers that are set (cmdline, ceiling, user); the ceiling is always set (missing = disabled). Cap at integrated in phase 0.
- `disabled`: axai writes status and exits 0. It opens no socket, creates no thread, spawns nothing, and touches nothing under DIR except DIR/ai/mode and DIR/ai/status/. Nothing else runs.
- Non-disabled: skeleton loop that re-reads the layers about every second, rewrites DIR/ai/mode on change, handles SIGTERM and SIGINT by writing `stopped` and exiting 0. No inference and no network.
- `aictl set-ceiling <mode>`: writes DIR/etc/ai/mode. Lowering needs no privilege. Raising, when DIR is `/`, needs euid 0 plus `--yes`; for any other DIR the privilege check is skipped (sandboxed test root). `autonomous` is refused in phase 0 with a clear message.
- `aictl stop`: sets the ceiling to `disabled` and sends SIGTERM (never a core-dumping signal) to the pid in axai.pid if that process exists. Idempotent.
- `aictl status`: prints ceiling, effective, state. `aictl mode`: prints the effective mode only.
- `aictl init-store` / `check-store`: create and verify the layout below; `check-store` exits nonzero if anything is missing or has the wrong mode.
- Exit codes: 0 ok, 1 usage, 2 bad config or refused action, 3 store check failed.

## Model store layout (docs/design/ai/08, 09; empty in phase 0)
DIR/etc/ai/{policy.d,grants} (0755), DIR/ai/{status,control,runtime,tasks,backends,cache,log} (0755), DIR/ai/models/{active,local} (0755), DIR/ai/state/{memory,audit} (0750). Per-user data (~/.ai) is not created in phase 0. No model files are created or fetched.

## Tests (all HOST-TESTED)
- W01: tests/test_aicfg.c unit tests (parse, aliases, min, fail closed, cap).
- W02: tests/test_axai.sh (disabled does nothing: file list diff and `ls /proc/<pid>/fd` not needed since it exits; running mode reacts to config change; SIGTERM exits 0; only SIGTERM or SIGKILL used).
- W03: tests/test_aictl.sh (set-ceiling rules, status, stop).
- W04: tests/test_store.sh (init, check, tamper detection, idempotent).
- W05: tests/test_independence.sh (OS works with AI off): static scans proving no core path depends on AI (no reference to `axai`, `aictl`, `/ai` or `/etc/ai` in kernel/, boot/, make/, Makefile, Kconfig, scripts/mkiso.sh and the init sources, with an explicit allowlist file), the built binaries import no network or process-spawning symbols (`nm -u`: no socket, connect, bind, listen, getaddrinfo, execve, fork, system, popen), and an end-to-end run with `disabled` that diffs the tree before and after.
- W06: Makefile, hook, SPDX and hygiene check (every new file has an SPDX line, no secrets or personal data, no personal home paths).
- W07: docs/ai-phase0.md and the final run-through of all tests, reporting exact output.

## Rules
SPDX MIT line on every file. Prose and comments in plain ASCII, no em dashes. No downloads, no network, no sudo, no QEMU needed. Scratch under $TMPDIR or ~/.cache/axiovarn/<id>. Never write outside your own worktree except scratch. Commit on your own branch agent/L13-Wxx after `git merge agent/L13-T040`. Report commit id to L13. Do not edit another worker's file; message that worker.
