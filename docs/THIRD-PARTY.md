<!-- SPDX-License-Identifier: MIT -->
# Third-party components

Archie keeps this list. Leads send entries with name, exact version, source URL, sha256 and license.

| Component | Version | License | Where | Notes |
|---|---|---|---|---|
| Limine boot protocol header | see third_party/limine-protocol | upstream license, see its LICENSE | third_party/limine-protocol | Notice kept |
| musl libc | 1.2.6 (pinned, pending import) | MIT | userspace, not yet on main | sha256 to be recorded by L05 |
| dash | pending | BSD and GPL parts, check mksignames | userspace, not yet on main | L05 avoids GPL generated files |
| toybox | pending | 0BSD | userspace, not yet on main | L05 |

## Host-only tools used by Axiovarn tooling (not bundled)
- openssl CLI (Apache-2.0 for OpenSSL 3.x): used by tools/ax (`axtrust`) for Ed25519 signatures on the build host. Not shipped in any image.
