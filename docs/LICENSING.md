<!-- SPDX-License-Identifier: MIT -->
# Licensing policy

Decided by JJ (CEO) on 2026-11-28, question Q94, option B. See LICENSE for the short version and LICENSES/ for the texts.

| Part | License |
|---|---|
| Original kernel | GPL-3.0-only, plus a syscall exception once adopted |
| Original system libraries | LGPL-3.0-only |
| Original development tools | MIT |
| Third-party components | Their upstream licenses |

## Syscall exception
Proprietary user space programs must be able to run on Axiovarn and use ordinary system calls. The exception must not cover proprietary kernel modules or modifications of GPL-covered kernel code. It is written from scratch and does not reuse the Linux note, which refers to GPL version 2. A draft is in LICENSES/Axiovarn-syscall-exception-DRAFT.txt. It is NOT adopted. It needs review by JJ, Atlas and legal counsel. Until then no SPDX line may include it.

## Rules for agents
- New original files carry an SPDX-License-Identifier line (GPL-3.0-only for kernel code, LGPL-3.0-only for original libraries, MIT for tools, tests and scripts).
- Imported code keeps its own notices and is listed in docs/THIRD-PARTY.md. Check compatibility before importing.
- LGPL libraries linked statically need a relinking provision. Track this per library.
- Future commits use the GitHub noreply address. History is not rewritten without CEO authorization.
