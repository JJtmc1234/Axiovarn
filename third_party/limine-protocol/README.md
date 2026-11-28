# Limine protocol (vendored)

- Upstream: https://github.com/limine-bootloader/limine-protocol
- Commit: 877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157 (2026-11-14); verified with `git rev-parse HEAD` after a pinned checkout.
- Files, all vendored unmodified:
  - include/limine.h -> kernel/include/ax/limine.h
  - PROTOCOL.md -> third_party/limine-protocol/PROTOCOL.md
    (sha256 3e702cd9dbfa2ead76eab5b34479fbc507b031d599b56fb5eb1db743cfd08f68, 2241 lines)
  - LICENSE -> third_party/limine-protocol/LICENSE
- License: 0BSD. limine.h carries `SPDX-License-Identifier: 0BSD` and the full notice. LICENSE is the
  repo's license text ("Copyright (C) 2022-2026 Mintsuki and contributors", 0BSD wording). Upstream does
  not name which files LICENSE covers, and PROTOCOL.md has no license line of its own; we treat LICENSE as
  covering the whole repository, including PROTOCOL.md.
- Fetched by L06-W02 with git clone on 2026-11-28; the files were read, nothing from them was executed.
- Verify: `sha256sum third_party/limine-protocol/PROTOCOL.md`
