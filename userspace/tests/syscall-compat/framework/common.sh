# SPDX-License-Identifier: MIT
# Shared by run-host.sh, run-qemu.sh, selftest.sh, check-linux.sh. Source it from bash, do not run it.
[ -n "${BASH_VERSION:-}" ] || { echo "common.sh needs bash (use: bash script.sh)" >&2; return 1 2>/dev/null || exit 1; }
FW_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$FW_DIR/../../../.." && pwd)
[ -f "$ROOT/kernel/include/ax/syscall.h" ] || { echo "common.sh: bad ROOT $ROOT (kernel/include/ax/syscall.h missing)" >&2; return 1 2>/dev/null || exit 1; }
# Default is a shared per-project dir, never a per-agent path and never /tmp. A caller-supplied AXT_CACHE is only
# ever used as the parent of mktemp -d directories; scripts rm -rf only those private mktemp dirs.
AXT_CACHE=${AXT_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/syscall-compat}
AXT_CC=${AXT_CC:-gcc}
# -ffile-prefix-map keeps absolute local paths out of failure messages. Word-split this in bash
# ($AXT_CFLAGS unquoted); zsh does not split.
AXT_CFLAGS="-static -nostdlib -ffreestanding -fno-pie -no-pie -fno-stack-protector -fno-toplevel-reorder -O1 -Wall -Wextra -ffile-prefix-map=$ROOT=. -I $ROOT/kernel/include -I $FW_DIR"
