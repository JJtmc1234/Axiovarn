#!/bin/sh
# SPDX-License-Identifier: MIT
# Stage 1 foreign-ELF exec refusal test (host). See test_foreign_exec.c for what is and is not covered.
# Exit 0 pass, 77 skip (reason on the last line), other = fail. Builds in a private mktemp dir under
# ~/.cache/axiovarn/translation (only that dir is removed). Writes nothing in the repo tree.
set -eu
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
command -v gcc >/dev/null 2>&1 || { echo "skip: gcc not found"; exit 77; }
base=${AX_CACHE:-$HOME/.cache/axiovarn}/translation
base=$(realpath -m "$base")   # resolve //tmp and symlinks before the /tmp check (and before mkdir)
case $base in /tmp|/tmp/*) echo "run.sh: refusing /tmp" >&2; exit 2;; esac
mkdir -p "$base"; out=$(mktemp -d "$base/stage1.XXXXXX")
trap 'rm -rf "${out:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
gcc -std=gnu11 -Wall -Wextra -O1 -g -DAX_EXEC_ENABLE -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$root/kernel/include" -o "$out/t" "$here/test_foreign_exec.c" "$root/kernel/exec/elf.c" "$root/kernel/exec/exec.c"
# A sanitizer report must exit with a status, never abort() (ABRT would raise a coredump popup).
ASAN_OPTIONS=abort_on_error=0:detect_leaks=1 UBSAN_OPTIONS=abort_on_error=0:print_stacktrace=1 "$out/t"
