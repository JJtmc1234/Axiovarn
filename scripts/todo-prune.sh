#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Move COMPLETED rows from TODO.md to docs/DONE.md. Archie runs this after every update of TODO.md.
set -euo pipefail
cd "$(dirname "$0")/.."
[ -f docs/DONE.md ] || printf '# Completed tasks\n\nMoved here from TODO.md by scripts/todo-prune.sh.\n\n| ID | Pri | State | Owner | Task |\n|---|---|---|---|---|\n' > docs/DONE.md
done_rows=$(grep -E '^\| T[0-9]+ \| P[0-9] \| COMPLETED \|' TODO.md || true)
[ -n "$done_rows" ] || { echo "nothing to prune"; exit 0; }
printf '%s\n' "$done_rows" >> docs/DONE.md
grep -vE '^\| T[0-9]+ \| P[0-9] \| COMPLETED \|' TODO.md > TODO.md.new && mv TODO.md.new TODO.md
echo "pruned $(printf '%s\n' "$done_rows" | wc -l) rows"
