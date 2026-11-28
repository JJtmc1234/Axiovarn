# SPDX-License-Identifier: MIT
"""FORMAT.md section 6.4 version test vectors against axmeta.compare_versions.

Source: docs/ax/FORMAT.md draft 1 (agent/L12-W02 commit 8e8a2810). The vectors
are copied verbatim; any change to the spec must be mirrored here.
"""
import unittest

import axtest

m = None

VECTORS = """\
1.0        1.0         0
1.0        1.0-0       0
1.0-1      1.0-2      -1
1.9        1.10       -1
1.01       1.1         0
1.0~rc1    1.0        -1
1.0~rc1    1.0~rc2    -1
1.0~~      1.0~       -1
1.0        1.0a       -1
1.0a       1.0b       -1
1.0        1.0.1      -1
1:0.1      2.0         1
1.0+git1   1.0         1
1.0.0      1.0         1
2.0-1.1    2.0-1       1
1.0a       1.0+       -1
1.0-1~bpo1 1.0-1      -1
"""


def setUpModule():
    global m
    m = axtest.load_tool("axmeta")


class SpecVectors(unittest.TestCase):
    def test_vectors(self):
        rows = [l.split() for l in VECTORS.splitlines() if l.strip()]
        self.assertEqual(len(rows), 17)
        for a, b, want in rows:
            with self.subTest(a=a, b=b):
                self.assertEqual(m.compare_versions(a, b), int(want))
                self.assertEqual(m.compare_versions(b, a), -int(want))


if __name__ == "__main__":
    unittest.main()
