<!-- SPDX-License-Identifier: MIT -->
# AI subsystem, section 13: kernel surface

Labels: DECIDED (JJ or docs), PROPOSED (this section), UNVERIFIED (needs a check). No code exists for any of this yet.

## Position

**PROPOSED: the AI subsystem adds no new kernel feature of its own.** The kernel offers general-purpose mechanisms that any program may use. Nothing in the kernel knows the word "AI", and nothing in the kernel is linked to a mode.

Why:
- DECIDED: inference need not be in the kernel; disabling AI must never impair ordinary OS functions (Q65). Every AI-specific kernel path is code that runs, and can break, with AI disabled.
- DECIDED: human-controlled recovery and shutdown are outside any AI's authority (ARCHITECTURE.md). The fewer AI-aware privileged paths exist, the less there is to audit for that guarantee.
- The kernel is young. T005, T006, T008 and T009 are not finished. Special AI interfaces now would freeze guesses into the syscall ABI (SYSCALL-ABI.md).
- DECIDED (PHILOSOPHY.md): no forced AI, no mandatory telemetry. A kernel with no AI code cannot enforce either by accident.

## What the AI daemons need, and where it comes from

| Need | Source | Status |
|---|---|---|
| Memory and process limits for model processes | PROPOSED (ruling A11): generic rlimits (AS, data, files, procs) plus the `aid` userspace watchdog. Budgets are tracked in `ai-broker` and `aid`, not the kernel. | Needs T005 (VM accounting) and T008 |
| CPU and I/O priority | PROPOSED: ordinary nice and scheduler classes; AI daemons run at low priority by default so the desktop stays responsive | T008 |
| Group resource control | PROPOSED (A11): no cgroups in the first release. Revisit only if a second subsystem (containers, package builds) needs it, then design it once for all. | UNVERIFIED who else needs it |
| Isolation of AI processes | PROPOSED: capabilities (below) plus filesystem permissions. `/ai` is a plain directory populated by `aimoded` and `aid` (or `/run/ai` plus symlink), not a kernel VFS node (A10, 13 wins over 01) | T009 VFS, capability task (does not exist yet) |
| Audit | PROPOSED: no AI audit hook. Reuse the structured JSONL kernel log (T011) and a generic capability-denial event. `ai-audit` writes the AI action log in userspace. | T011 |
| Caller identity for `aid` and `ai-broker` | PROPOSED: peer credentials on Unix sockets (SO_PEERCRED-style). Requested by section 06. | Needs T008 and the socket layer (no task exists) |
| Mode change and kill switch | PROPOSED (A10): userspace. `aimoded` and `aictl` act through generic capabilities and signals, so they work with `aid` hung. No kernel flag. | T008 (signals, T025) |
| File-change notification | PROPOSED (A10, new): inotify-style facility so `aimoded` can watch `/etc/ai/` and `/ai/control/stop`. Generic, useful to any service. | no task exists |
| Secure attention key | PROPOSED (A10, new): a generic hotkey path where the input layer runs an init-configured action (SysRq/SAK style). The kill chord of section 04 is one configured action, which `init` maps to `aictl stop`. **The mechanism is generic and contains nothing AI-specific; the kernel never learns what the action does.** Also the base for the trusted consent prompt (A8) on text consoles. | no task exists (trusted input path) |
| Randomness (sampling seeds, key material) | Kernel RNG | T020 |
| Accelerator / GPU | See below | T022, T023, driver work in 0.6 |

## Capabilities

DECIDED: fine-grained capabilities are part of the privilege model. PROPOSED rules for AI processes, using only generic capabilities:
- AI daemons run as an unprivileged service user with a small capability set. No CAP_SYS_ADMIN equivalent, no raw disk access, no module loading, no ability to signal or kill init or the recovery tools.
- **PROPOSED: the capabilities that control power state, recovery mode, snapshot rollback and shutdown cannot be granted to an AI service user by any mode, including "autonomous".** This is a fixed deny in the capability policy, not a config option, so that DECIDED human-only recovery holds even if a config file is edited by the AI. Whether the owner may override it is an open question.
- Mode changes (disabled/assistant/integrated/autonomous) are userspace policy (`aimoded`) that grants or revokes generic capabilities and file access. The kernel only sees capabilities. Consent prompts belong to the permission broker (A8), never to the kernel.
- "Autonomous" means more capabilities granted to the service user through the normal elevation path, with the grant logged. It does not mean a bypass.

## Accelerators and GPU

- PROPOSED: the kernel exposes an accelerator the same way as any device: a device node plus mmap of its buffers, with permissions by owner and mode. No "AI device class".
- PROPOSED: CPU inference is the baseline and works with zero accelerator support. Accelerator use is an optimization (UNVERIFIED how fast CPU-only is on target hardware; no benchmark has been run).
- GPU work belongs to the 0.6 graphics milestone (ROADMAP.md). The AI subsystem is a customer of that driver model, not a driver author. This section only asks that the GPU driver interface allow compute-only clients without a display server, and per-client memory limits.
- DMA and bus addresses come from T023, enumeration from T022. An IOMMU is needed before any untrusted process gets direct device DMA (UNVERIFIED whether on the roadmap).

## Alternatives rejected

- In-kernel inference or an in-kernel model runtime: violates DECIDED userspace inference, adds crash risk to ordinary computing.
- An `ai` syscall family, a kernel mode flag or a kernel-resident `/ai` node (section 01's first table): ABI frozen too early, creates AI-aware privileged code. Section 01 is corrected per A10.
- A dedicated AI cgroup or scheduler class: no cgroups in the first release (A11); rlimits plus the `aid` watchdog cover the need.
- Kernel-enforced AI audit trail separate from the log: duplicates T011; a second log cannot be trusted more than the first.

## Dependencies

T005 (VM and accounting), T008 (scheduler, process groups; T025 for groups and sessions), T009 (VFS for `/ai`), T011 (JSONL log), T020 (RNG), T022 (PCI), T023 (DMA), plus generic features with no task today. Missing tasks to relay: capability model, IOMMU, Unix sockets with peer credentials, file-change notification, secure attention key / trusted input path.

## Open questions

1. Can the owner override the fixed deny on recovery, shutdown and rollback? Ruling C5 goes to Archie for JJ and Atlas. Proposed answer: no capability exists for AI principals at any setting, while a human root keeps full authority.
2. Is a group resource limit wanted by anyone besides AI? (L10, L12)
3. Is an IOMMU planned, and for which milestone?
4. Should model files be mmapped from the page cache with a size cap, or is a plain rlimit enough? (UNVERIFIED, depends on T005 behavior.)
5. Is the secure attention key isolated from synthetic input under Wayland? UNVERIFIED; goes to the desktop team via L13.

Round 2: rulings applied A10, A11 (also A5, A8, A9 names)
