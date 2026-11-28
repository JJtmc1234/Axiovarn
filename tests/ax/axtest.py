# SPDX-License-Identifier: MIT
"""Shared helpers for the ax host tests (stdlib only).

Tests import tools from tools/ax/. If a tool has not landed yet, the test
module is skipped with a clear reason; it is never reported as passing.
"""
import importlib
import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
# AX_TOOLS_DIR overrides the tool location (e.g. to test a sibling branch checkout).
TOOLS = os.environ.get("AX_TOOLS_DIR") or os.path.join(ROOT, "tools", "ax")
FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)


def load_tool(name):
    """Import tools/ax/<name>.py or raise unittest.SkipTest if absent."""
    if not os.path.exists(os.path.join(TOOLS, name + ".py")):
        raise unittest.SkipTest("tools/ax/%s.py has not landed yet" % name)
    return importlib.import_module(name)


def mkdtemp(prefix="axtest-"):
    """Scratch dir under ~/.cache/axiovarn/ax-tests (project rule: not /tmp).

    Callers remove it themselves (addCleanup(shutil.rmtree, d, True)).
    """
    import tempfile
    root = os.environ.get("AX_TEST_TMP") or os.path.join(os.path.expanduser("~"), ".cache", "axiovarn", "ax-tests")
    os.makedirs(root, exist_ok=True)
    return tempfile.mkdtemp(prefix=prefix, dir=root)
