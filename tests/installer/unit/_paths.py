# SPDX-License-Identifier: MIT
"""Locate installer tool modules. AXIOVARN_INSTALLER_TOOLS may hold several tools/installer
directories separated by ':' to test sibling worktrees before they are merged. The in-repo
tools/installer is always searched last. Never touches /dev."""
import os, sys
_here = os.path.dirname(os.path.abspath(__file__))
_repo = os.path.abspath(os.path.join(_here, "..", "..", "..", "tools", "installer"))
DIRS = [os.path.abspath(d) for d in (os.environ.get("AXIOVARN_INSTALLER_TOOLS") or "").split(":") if d] + [_repo]
for _d in reversed(DIRS):
    if _d not in sys.path:
        sys.path.insert(0, _d)


def find(rel):
    """Absolute path of tools/installer/<rel> from the first directory that has it."""
    for d in DIRS:
        p = os.path.join(d, rel)
        if os.path.exists(p):
            return p
    raise FileNotFoundError(f"{rel} not found in {DIRS}")


# Scratch lives under ~/.cache/axiovarn/scratch, never /tmp (Archie rule). Also no core dumps.
import resource, tempfile
_scratch = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
os.makedirs(_scratch, exist_ok=True)
tempfile.tempdir = _scratch
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
