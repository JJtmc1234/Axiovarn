Hygiene lint (rule: scripts never `rm -rf` a path they did not create; no per-agent default dirs). Run: `sh tests/host/hygiene_lint/lint.sh` (run-all runs it via run.sh).
allowlist.txt is keyed by path + class + hash of the matched line (not the line number), so line shifts never turn it red; a hit not listed fails, a listed entry that no longer matches is only a WARN.
After merging fix branches or edits by other owners run `sh tests/host/hygiene_lint/lint.sh --regen`, review any entry marked NEW (set KNOWN/SAFE, owner, reason) and commit allowlist.txt.

Limits (heuristic text scan, per file; a hit is a prompt to look, absence of a hit is not a proof):
- Provable = assigned only from an unwrapped `$(mktemp ...)`/backtick, from a `$$` name, from a plain subpath of such a variable, or from `B=$(mktemp ...); OWN=$B` on one line (plus `OWN=""`, accepted only for the bare variable, never `"$OWN"/x`). `..` in a path is always a hit.
- The flag idiom `[ "$own" = 1 ] && rm -rf "$B"` is accepted only if every `own=1` directly follows a mktemp assignment; it trusts that B is not reassigned from the caller on the same path afterwards (not checked).
- Not seen: sourcing (`. lib.sh` variables), eval/indirect expansion (`${!v}`), variables built in functions, `rm` hidden behind xargs/find -delete/`$RM`/aliases, rm paths passed as function arguments (`rm -rf "$1"` is always a hit: conservative), loops over caller lists.
- Identical lines in one file share one allowlist entry. Env AXV_LINT_DISABLE exists only for the mutation proof.
