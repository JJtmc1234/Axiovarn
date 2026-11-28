# SPDX-License-Identifier: MIT
import contextlib
import io
import json
import os
import tempfile
import unittest

import flake_report as F


def run(fw="uefi", accel="kvm", smp=2, ram="256M", irq="default", outcome="pass", rep=1,
        hang=False, note="", run_dir=None, **extra):
    d = {"schema": 1, "type": "run", "cell": {"firmware": fw, "accel": accel, "smp": smp,
         "ram": ram, "irqchip": irq}, "repeat": rep, "outcome": outcome, "rc": 0,
         "elapsed_s": 5.0, "note": note, "suspected_firmware_hang": hang, "run_dir": run_dir}
    d.update(extra)
    return d


def write(path, objs, raw=()):
    with open(path, "w") as f:
        for o in objs:
            f.write(json.dumps(o) + "\n")
        for r in raw:
            f.write(r + "\n")


class WilsonTest(unittest.TestCase):
    def test_hand_computed_8_of_10(self):
        # p=.8 n=10 z=1.959964: centre=.716746, half=.226583 -> (.490, .943), matches published tables
        lo, hi = F.wilson(8, 10)
        self.assertAlmostEqual(lo, 0.4902, places=3)
        self.assertAlmostEqual(hi, 0.9433, places=3)

    def test_zero_successes(self):
        lo, hi = F.wilson(0, 10)
        self.assertEqual(lo, 0.0)
        self.assertAlmostEqual(hi, 0.2775, places=3)

    def test_all_successes(self):
        lo, hi = F.wilson(10, 10)
        self.assertAlmostEqual(lo, 0.7225, places=3)
        self.assertAlmostEqual(hi, 1.0, places=9)

    def test_n_zero(self):
        self.assertEqual(F.wilson(0, 0), (None, None))
        self.assertEqual(F.fmt_rate(0, 0), "n/a")


class LoadTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.p = os.path.join(self.tmp.name, "r.jsonl")

    def tearDown(self):
        self.tmp.cleanup()

    def test_meta_end_ignored_not_malformed(self):
        write(self.p, [{"schema": 1, "type": "meta"}, run(), {"schema": 1, "type": "end", "runs": 1}])
        runs, bad = F.load([self.p])
        self.assertEqual((len(runs), bad), (1, []))

    def test_malformed_reported(self):
        bad_run = run()
        del bad_run["outcome"]
        no_cell = {"schema": 1, "type": "run", "outcome": "pass"}
        write(self.p, [run(), bad_run, no_cell, run(schema=2), run(outcome="weird")],
              raw=["{not json", "[1,2]"])
        runs, bad = F.load([self.p])
        self.assertEqual(len(runs), 1)
        self.assertEqual(len(bad), 6)
        self.assertEqual(sorted(b[1] for b in bad), [2, 3, 4, 5, 6, 7])
        self.assertIn("Malformed result lines: 6", F.report(runs, bad, [self.p]))

    def test_empty_file_and_empty_report(self):
        open(self.p, "w").close()
        runs, bad = F.load([self.p])
        text = F.report(runs, bad, [self.p])
        self.assertIn("No runs to report.", text)
        self.assertIn("Runs: 0 in 0 cell(s)", text)

    def test_missing_irqchip_defaults(self):
        o = run()
        del o["cell"]["irqchip"]
        write(self.p, [o])
        runs, _ = F.load([self.p])
        self.assertEqual(list(F.tally(runs))[0][5], "default")

    def test_missing_file_is_oserror(self):
        with self.assertRaises(OSError):
            F.load([os.path.join(self.tmp.name, "nope.jsonl")])


class ReportTest(unittest.TestCase):
    def runs(self):
        r = [run(rep=i, outcome="pass") for i in range(1, 9)]                 # kvm default 8 pass
        r += [run(rep=9, outcome="timeout", hang=True, note="suspected_firmware_hang rip=0x1",
                  run_dir="/home/someone/.cache/axiovarn/flake-matrix.1/uefi-kvm-9")]
        r += [run(rep=10, outcome="fail", run_dir="/home/someone/.cache/axiovarn/x/y")]
        r += [run(irq="split", rep=i, outcome="pass") for i in range(1, 11)]  # split 10/10
        r += [run(accel="tcg", outcome="harness_error", rep=1),
              run(accel="tcg", outcome="crash", rep=2, run_dir="/srv/elsewhere/a/b/c"),
              run(accel="tcg", outcome="pass", rep=3)]
        return r

    def test_counts_and_rates(self):
        cells = F.tally(self.runs())
        d = cells[("", "uefi", "kvm", "2", "256M", "default")]
        self.assertEqual((d.n, d.pass_, d.timeout, d.fail, d.hangs), (10, 8, 1, 1, 1))
        t = cells[("", "uefi", "tcg", "2", "256M", "default")]
        self.assertEqual((t.n, t.pass_, t.fail, t.herr, t.total), (2, 1, 1, 1, 3))
        o = F.overall(cells)
        self.assertEqual((o.n, o.pass_, o.herr), (22, 19, 1))

    def test_report_text(self):
        text = F.report(self.runs(), [], ["a"], home="/home/someone")
        self.assertIn("| uefi kvm smp=2 ram=256M irqchip=default | 10 | 8 | 1 | 1 | 0 | 80.0% (49.0% to 94.3%) |", text)
        self.assertIn("| uefi kvm smp=2 ram=256M irqchip=split | 10 | 10 | 0 | 0 | 0 | 100.0% (72.2% to 100.0%) |", text)
        self.assertIn("+20.0 points", text)
        self.assertIn("overlap: no demonstrated difference", text)
        self.assertIn("suspected_firmware_hang rip=0x1", text)
        self.assertIn("`<cache>/flake-matrix.1/uefi-kvm-9`", text)
        self.assertIn("`<cache>/x/y`", text)
        self.assertIn("`<path>/b/c`", text)
        self.assertNotIn("/home/", text)
        self.assertNotIn("someone", text)

    def test_non_overlapping_intervals_stated(self):
        r = [run(outcome="pass", rep=i) for i in range(30)]
        r += [run(irq="split", outcome="timeout", rep=i) for i in range(30)]
        text = F.report(r, [], ["a"])
        self.assertIn("do not overlap: likely different", text)
        self.assertIn("-100.0 points", text)

    def test_no_matched_cells(self):
        text = F.report([run(), run(accel="tcg")], [], ["a"])
        self.assertIn("No matched cells", text)
        self.assertIn("## Suspected firmware hangs\n\nNone.", text)

    def test_all_harness_errors_has_no_rate(self):
        text = F.report([run(outcome="harness_error")], [], ["a"])
        self.assertIn("| 0 | 0 | 0 | 0 | 1 | n/a |", text)

    def test_hang_without_flag_is_plain_timeout(self):
        text = F.report([run(outcome="timeout")], [], ["a"])
        self.assertIn("## Suspected firmware hangs\n\nNone.", text)
        self.assertIn("| timeout |", text)

    def test_deterministic(self):
        self.assertEqual(F.report(self.runs(), [], ["a"]), F.report(self.runs(), [], ["a"]))

    def test_placeholder(self):
        self.assertEqual(F.placeholder(None), "(no run dir recorded)")
        self.assertEqual(F.placeholder("<cache>/x"), "<cache>/x")
        self.assertEqual(F.placeholder("rel/dir"), "rel/dir")
        self.assertEqual(F.placeholder("/home/u/work/a/b", home="/home/u"), "<path>/a/b")
        self.assertEqual(F.placeholder("/home/u/.cache/axiovarn/r/1", home="/home/u"), "<cache>/r/1")


class CliTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                rc = F.main(list(args))
            except SystemExit as e:
                rc = e.code
        return rc, out.getvalue(), err.getvalue()

    def test_merge_dedupes_and_combines(self):
        a, b, m = (os.path.join(self.d, x) for x in ("a.jsonl", "b.jsonl", "m.jsonl"))
        write(a, [{"schema": 1, "type": "meta"}, run(rep=1), run(rep=2)])
        write(b, [{"schema": 1, "type": "meta"}, run(rep=2), run(rep=3, outcome="fail")])
        rc, out, _ = self.cli(a, b, "--merge", m)
        self.assertEqual(rc, 0)
        with open(m) as f:
            self.assertEqual(len(f.read().splitlines()), 3)
        self.assertIn("Runs: 3 in 1 cell(s) from 2 file(s)", out)

    def test_missing_input_rc2(self):
        rc, _, err = self.cli(os.path.join(self.d, "nope"))
        self.assertEqual(rc, 2)
        self.assertIn("flake_report:", err)

    def test_history_needs_date(self):
        a = os.path.join(self.d, "a.jsonl")
        write(a, [run()])
        rc, _, _ = self.cli(a, "--history", os.path.join(self.d, "F.md"))
        self.assertEqual(rc, 2)

    def test_history_accumulates_and_replaces(self):
        a = os.path.join(self.d, "a.jsonl")
        h = os.path.join(self.d, "FLAKES.md")
        with open(h, "w") as f:
            f.write("# Flakes\n\nHand written intro.\n")
        write(a, [run(rep=i) for i in range(4)] + [run(outcome="timeout", hang=True, rep=5)])
        self.assertEqual(self.cli(a, "--history", h, "--date", "2026-11-28", "--label", "first")[0], 0)
        self.assertEqual(self.cli(a, "--history", h, "--date", "2026-11-29", "--label", "second")[0], 0)
        self.assertEqual(self.cli(a, "--history", h, "--date", "2026-11-28", "--label", "first")[0], 0)  # replace
        with open(h) as f:
            text = f.read()
        self.assertIn("Hand written intro.", text)
        rows = [x for x in text.splitlines() if x.startswith("| 2026-")]
        self.assertEqual(len(rows), 2)
        self.assertEqual(text.count("<!-- flake-history -->"), 1)
        self.assertIn("| 2026-11-28 | first | 5 | 4 | 1 | 0 | 0 | 80.0% (37.6% to 96.4%) | 1 |", text)

    def test_out_file(self):
        a, o = os.path.join(self.d, "a.jsonl"), os.path.join(self.d, "r.md")
        write(a, [run()])
        rc, out, _ = self.cli(a, "--out", o)
        self.assertEqual((rc, out), (0, ""))
        with open(o) as f:
            self.assertTrue(f.read().startswith("# Flake report"))


if __name__ == "__main__":
    unittest.main()
