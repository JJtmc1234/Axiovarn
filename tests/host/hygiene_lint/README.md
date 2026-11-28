Hygiene lint (rule: scripts never `rm -rf` a path they did not create; no per-agent default dirs). Run: `sh tests/host/hygiene_lint/lint.sh` (run-all runs it via run.sh).
allowlist.txt is keyed by path + class + hash of the matched line (not the line number), so line shifts never turn it red; a hit not listed fails, a listed entry that no longer matches is only a WARN.
After merging fix branches or edits by other owners run `sh tests/host/hygiene_lint/lint.sh --regen`, review any entry marked NEW (set KNOWN/SAFE, owner, reason) and commit allowlist.txt.
