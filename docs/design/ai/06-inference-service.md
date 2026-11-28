<!-- SPDX-License-Identifier: MIT -->
# 06 Inference service (T028, L13-W06)

Labels: DECIDED (JJ/docs), PROPOSED (this doc), UNVERIFIED (needs a test or source). Design only. Binary names are placeholders, as `prominit` and `ppm` are.

## Scope
The userspace boundary between anything that wants model inference and the code that runs models. Kernel-side surface is section 13; assumptions I make about it are listed at the end. Names follow 15-review.md: `aimoded`, `aid`, `ai-broker`, `ai-audit`, CLI `aictl`.

## Fixed constraints
- DECIDED: modes disabled / assistant / integrated / autonomous. Disabling never impairs ordinary OS functions.
- DECIDED: inference need not be in the kernel. Telemetry level 0 by default (the level lives in `/etc/telemetry/level`, not under `/ai`; A6). AI state is exposed as files under `/ai`. Recovery and shutdown are outside any AI's authority.
- DECIDED: no forced AI integration; ordinary computing never depends on AI.

## Process model
- PROPOSED: one supervisor, `aid` (AI daemon), started by init as an ordinary optional service. It does no inference itself. It owns the socket and the lifecycle of backend workers. It has no policy of its own (A9): mode and kill authority belong to `aimoded`, grants and permission prompts to `ai-broker`.
- PROPOSED: inference runs in separate **backend worker** processes, one per (backend, loaded model). A worker crash kills only that worker; `aid` restarts it with backoff or reports failure. Workers can be Python, C++ or Rust (ARCHITECTURE allows all three for AI infrastructure).
- PROPOSED: backends are plugins in the sense of an executable plus a manifest in `/ai/backends/<name>/` (supported model formats, devices, capabilities). `aid` speaks one internal worker protocol to all of them. Adding a backend never requires changing clients.
- Rejected: in-process backend libraries inside `aid` (a buggy backend takes down policy and every client). Rejected: one daemon per app (duplicates models in RAM/VRAM).

## Client API
- PROPOSED: a Unix domain stream socket `/run/ai/aid.sock`, with `/ai/runtime/sock` as a symlink to it (A5), plus a file view for shell use (see below). Framing: length-prefixed messages, JSON bodies for control, streamed chunks for tokens. Requests: `list-models`, `load`, `unload`, `complete`, `chat`, `embed`, `cancel`, `status`. Streaming with explicit cancel is required so a client can always stop a generation.
- PROPOSED: caller identity comes from the kernel (peer credentials on the socket), never from the request body. Per-uid and per-app quotas and allowed models come from config in `/etc/ai/`. Clients use short connect and request timeouts, because socket activation means a connect blocks until `aid` starts (D10).
- PROPOSED: file view for shells, in keeping with "everything is a file": `/ai/models/<name>/<version>/` (read-only listing), `/ai/status/` (one file per fact), `/ai/mode` (read-only effective value written by `aimoded`), and `ai-ask`, a client helper for pipes (A2; control is `aictl`, not `ai-ask`). The socket stays the real API; files are a convenience layer. `/ai` is a plain directory populated by `aimoded` and `aid`, not a synthetic or kernel filesystem (A10).
- How callers use it: apps link a thin client library (C first, bindings later); shells use `ai-ask`, which is a client like any other. Nothing in core (boot, login, shell prompts, core packages) calls `ai-ask` or `aid` (D10); the desktop and any "assistant" UI are ordinary clients. No client gets special sockets. Integrated/autonomous features are clients too, with extra granted capabilities, not backdoors into `aid`.
- Rejected: HTTP on localhost as the primary API (port exposure, no peer credentials). It may be offered later as an optional bridge, off by default. Rejected: D-Bus dependency, since it would make AI depend on a bus the base OS may not run.

## Modes and enforcement
- PROPOSED: mode is owned by `aimoded` and exposed read-only at `/ai/mode`; the persistent ceiling is in `/etc/ai/`. `aid` only reads it and obeys. `/ai/control/stop` halts all generation; `aid` must honor it immediately. `disabled`: `aid` is not started at all, so no code path, no memory, no sockets. Clients get a clean "service unavailable" error and must degrade gracefully. `assistant`: answers only, no tool use. `integrated`: tools allowed from a granted list. `autonomous`: also may initiate actions, still bounded by capabilities below.
- PROPOSED: mode changes take effect without reboot and only by a human-authenticated action (root/graphical elevation). An AI client can never change mode, and `aid` rejects mode writes whose peer is a worker or an AI-driven agent session.
- PROPOSED (A9): agent tool calls are not executed by `aid`. Flow: agent -> `aid` returns a proposal -> `ai-broker` checks the invoking user's capability and the agent's grant, takes the stricter, then runs the call or prompts through the permission broker (A8). `aid`, the model and clients never render prompts. Audit is written by `ai-audit`.
- DECIDED: recovery and shutdown stay outside AI authority. Concretely, PROPOSED: no capability that grants shutdown/reboot/recovery/snapshot-rollback is ever issuable to an AI-driven session, and the init system and recovery shell do not depend on `aid` running.

## Sandboxing and resource limits
- PROPOSED: each worker runs as its own unprivileged uid (`ai-worker`), with: no network by default, read-only access to its model directory, a private scratch dir, no access to user homes. Models are data, never executed code; backends are the only code, installed through the package manager and verified like other packages.
- PROPOSED: per-worker limits set by `aid` via kernel mechanisms: memory cap, CPU share/priority below interactive tasks, open-file and process count, and a wall-clock timeout per request. Inference is lower priority than the UI so a model never freezes the desktop. Per W13's section (PROPOSED there): generic rlimits plus process groups and nice/scheduler classes only, no AI-specific or cgroup-style kernel feature. `aid` enforces anything beyond rlimits itself with a watchdog (kill on overrun).
- PROPOSED: model load checks free RAM/VRAM first and refuses rather than swapping the machine to death. An idle unload timer frees memory; all defaults configurable by the owner.
- Rejected as default: running workers as the calling user (leaks prompts across users, breaks quotas). Allowed only for an optional single-user "personal mode", which is a config choice, not default.

## GPU and accelerator access
- PROPOSED: only workers may open accelerator device nodes (`/dev/...` names owned by W13/driver teams), granted by group membership, not by `aid` passing fds ad hoc. Multiple workers share a device through the driver's own queueing; `aid` serializes loads and reports VRAM use. CPU fallback is always available and is the baseline: the service must work with no GPU.
- UNVERIFIED: which vendor APIs (Vulkan compute, ROCm, CUDA, OpenCL) will exist on Axiovarn, since GPU driver work is not in TODO yet. Backends declare what they need in the manifest, including weight formats (GGUF/safetensors per W09); the design does not assume one.

## Lifecycle under init
- PROPOSED: `aid` is an optional service with socket activation: init listens on `/run/ai/aid.sock` and starts `aid` on first connection when mode is not `disabled`. Workers are children of `aid` and are stopped when it stops. `aid` is ordered after local filesystems, and nothing in the boot path or login waits on it. On stop it cancels requests and unloads models within a timeout, then init force-kills.
- PROPOSED: logs go to the structured JSONL log; request content is not logged by default (privacy), only metadata (caller, model, tokens, duration, outcome). Telemetry stays level 0; `aid` makes no outbound connections unless a backend is explicitly given network permission by the owner, e.g. for a remote backend.
- PROPOSED: multiple backends include local engines and, optionally, a remote-endpoint backend that forwards to a user-configured server; it is off unless configured and clearly marked in `/ai/status` so the owner knows when data leaves the machine.

## Open questions
1. Exact rlimit syscalls and accelerator device-node names (section 13).
2. File-change notification is needed by `aimoded` (A10) and is not yet a kernel task.
3. Capability schema for integrated/autonomous grants lives in section 04; confirm it matches `ai-broker` checks.
4. Model package format and signature policy: package manager (T012) interaction.
5. GPU API support timeline.

## Kernel-surface assumptions for W13
No AI-specific kernel feature, no mode flag, no AI audit hook, `/ai` is plain files (A10, section 13). Generic only: peer credentials on Unix sockets (SO_PEERCRED-style); rlimits (address space, data, files, processes); nice/scheduler priority; process groups; accelerator device nodes with group-based access; ability to mmap large read-only model files efficiently (page cache behaviour matters); no kernel dependence on `aid`. Capabilities: `aid` mode changes only grant/revoke generic capabilities and file access. The deny on power, recovery, snapshot-rollback and shutdown capabilities for any AI service user, in every mode, is a fixed kernel capability policy (W13), and `aid` never tries to grant them.

Round 2: rulings applied A2, A5, A9, A10, D10 (also A6 and A8 references).
