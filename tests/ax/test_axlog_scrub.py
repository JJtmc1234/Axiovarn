# SPDX-License-Identifier: MIT
"""Credential scrubbing in axlog (LOGGING.md: no secrets in the log). W12.

Covers user:pass@ with and without a scheme, nested values, the validator,
and that ordinary text is left alone. Host-only; files in a private temp dir.
"""
import json
import os
import shutil
import tempfile
import unittest

import axtest

axlog = None


def setUpModule():
    global axlog
    axlog = axtest.load_tool("axlog")


class Scrub(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="axlogscrub-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.log = os.path.join(self.tmp, "ax.jsonl")

    def written(self, **fields):
        with axlog.LogWriter(self.log, fsync=False) as w:
            w.log("repo.add", **fields)
        with open(self.log, encoding="utf-8") as f:
            raw = f.read()
        return raw, [json.loads(l) for l in raw.splitlines()][-1]

    def test_with_scheme(self):
        raw, rec = self.written(repo="core", url="https://tester:SECRET@mirror.example/ax")
        self.assertNotIn("SECRET", raw)
        self.assertEqual(rec["url"], "https://mirror.example/ax")

    def test_without_scheme(self):
        raw, rec = self.written(url="tester:SECRET@localhost/path")
        self.assertNotIn("SECRET", raw)
        self.assertEqual(rec["url"], "localhost/path")

    def test_inside_message_and_nested_values(self):
        raw, rec = self.written(msg="fetch failed for tester:SECRET@localhost/path (retrying)",
                                data={"urls": ["tester:SECRET@a.example", "x"]},
                                error={"code": "E_NETWORK", "detail": "GET //tester:SECRET@b.example failed"})
        self.assertNotIn("SECRET", raw)
        self.assertIn("localhost/path (retrying)", rec["msg"])

    def test_empty_password_and_port(self):
        raw, rec = self.written(a="git+ssh://u:@h/x", b="u:pw@h:8080/x")
        self.assertNotIn("u:pw", raw)
        self.assertEqual(rec["a"], "git+ssh://h/x")
        self.assertEqual(rec["b"], "h:8080/x")

    def test_ordinary_text_is_untouched(self):
        vals = {"a": "maintainer a@b.example", "b": "time 12:30:00 ok", "c": "Name: foo@bar",
                "d": "key:value", "e": "https://mirror.example/ax"}
        _, rec = self.written(**vals)
        for k, v in vals.items():
            self.assertEqual(rec[k], v)

    def test_validator_flags_leaked_credentials(self):
        base = {"v": 1, "ts": "2026-11-28T08:15:30.123Z", "seq": 1, "event": "x", "level": "info"}
        for leaked in ("https://u:p@h/", "tester:SECRET@localhost/path"):
            probs = axlog.validate_record(dict(base, msg=leaked))
            self.assertIn("credentials in line", probs, leaked)
        self.assertEqual(axlog.validate_record(dict(base, msg="ok a@b.example 12:30")), [])
        self.assertEqual(axlog.validate_file(self.log) if os.path.exists(self.log) else [], [])


if __name__ == "__main__":
    unittest.main()
