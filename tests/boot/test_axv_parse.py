# SPDX-License-Identifier: MIT
import json, os, subprocess, sys, tempfile, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axv_parse as P

HERE = os.path.dirname(os.path.abspath(__file__))
GOOD = ("AXV-TEST BEGIN fs\nAXV-TEST PASS fs.a\nAXV-TEST SKIP fs.b no disk\n"
        "AXV-TEST END fs pass=1 fail=0 skip=1\n")


class T(unittest.TestCase):
    def test_good(self):
        r = P.parse(GOOD)
        self.assertTrue(r.ok)
        self.assertEqual(r.suites["fs"].seen("SKIP"), 1)
        self.assertEqual(r.suites["fs"].cases[1], {"name": "fs.b", "status": "SKIP", "reason": "no disk"})
        s = r.suites["fs"]; self.assertEqual((s.complete, s.pass_n, s.fail_n, s.skip_n), (True, 1, 0, 1))

    def test_empty_and_noise_only(self):
        self.assertFalse(P.parse("").ok)
        self.assertFalse(P.parse("booting...\nOVMF stuff\n").ok)

    def test_noise_interleaved(self):
        t = "BdsDxe: loading\n" + GOOD.replace("AXV-TEST PASS", "\x1b[0m kernel: tick\nAXV-TEST PASS")
        self.assertTrue(P.parse(t).ok)

    def test_crlf_and_bare_cr(self):
        self.assertTrue(P.parse(GOOD.replace("\n", "\r\n")).ok)
        self.assertTrue(P.parse(GOOD.replace("\n", "\r")).ok)

    def test_bytes_and_invalid_utf8(self):
        self.assertTrue(P.parse(b"\xff\xfe junk\n" + GOOD.encode()).ok)

    def test_marker_not_at_column_zero_ignored(self):
        self.assertFalse(P.parse(" AXV-TEST BEGIN fs\n" + GOOD[GOOD.index("\n") + 1:]).ok)
        self.assertFalse(P.parse("x AXV-TEST BEGIN fs\n").ok)

    def test_missing_end(self):
        r = P.parse("AXV-TEST BEGIN fs\nAXV-TEST PASS fs.a\n")
        self.assertFalse(r.ok)
        self.assertTrue(any("missing END" in p for p in r.all_problems()))

    def test_truncated_end_line(self):
        self.assertFalse(P.parse("AXV-TEST BEGIN fs\nAXV-TEST PASS fs.a\nAXV-TEST END fs pass=1 fa").ok)

    def test_end_without_begin(self):
        self.assertFalse(P.parse("AXV-TEST END fs pass=0 fail=0 skip=0\n").ok)

    def test_count_mismatch(self):
        for end in ("pass=2 fail=0 skip=1", "pass=1 fail=1 skip=1", "pass=1 fail=0 skip=0"):
            t = GOOD.replace("pass=1 fail=0 skip=1", end)
            self.assertFalse(P.parse(t).ok, end)

    def test_fail_case(self):
        t = ("AXV-TEST BEGIN s\nAXV-TEST FAIL s.x bad value 3 != 4\nAXV-TEST END s pass=0 fail=1 skip=0\n")
        r = P.parse(t)
        self.assertFalse(r.ok)
        self.assertEqual(r.suites["s"].cases[0], {"name": "s.x", "status": "FAIL", "reason": "bad value 3 != 4"})

    def test_end_claims_zero_fail_but_fail_seen(self):
        t = "AXV-TEST BEGIN s\nAXV-TEST FAIL s.x r\nAXV-TEST END s pass=0 fail=0 skip=0\n"
        self.assertFalse(P.parse(t).ok)

    def test_duplicates(self):
        self.assertFalse(P.parse(GOOD.replace("PASS fs.a\n", "PASS fs.a\nAXV-TEST PASS fs.a\n")).ok)
        self.assertFalse(P.parse(GOOD + GOOD).ok)  # dup BEGIN and END
        self.assertFalse(P.parse(GOOD + "AXV-TEST END fs pass=1 fail=0 skip=1\n").ok)

    def test_pass_then_fail_same_case_not_masked(self):
        t = "AXV-TEST BEGIN s\nAXV-TEST PASS s.x\nAXV-TEST FAIL s.x oops\nAXV-TEST END s pass=1 fail=0 skip=0\n"
        self.assertFalse(P.parse(t).ok)

    def test_case_outside_suite_and_wrong_suite(self):
        self.assertFalse(P.parse("AXV-TEST PASS s.x\n" + GOOD).ok)
        self.assertFalse(P.parse(GOOD.replace("PASS fs.a", "PASS other.a")).ok)
        self.assertFalse(P.parse(GOOD.replace("PASS fs.a", "PASS fs.")).ok)

    def test_nested_or_unclosed_suite(self):
        t = "AXV-TEST BEGIN a\nAXV-TEST BEGIN b\nAXV-TEST END b pass=0 fail=0 skip=0\n"
        self.assertFalse(P.parse(t).ok)
        t = "AXV-TEST BEGIN a\nAXV-TEST END a pass=0 fail=0 skip=0\nAXV-TEST BEGIN b\nAXV-TEST END b pass=0 fail=0 skip=0\n"
        self.assertTrue(P.parse(t).ok)

    def test_malformed_markers(self):
        for bad in ("AXV-TEST", "AXV-TEST BOGUS x", "AXV-TEST BEGIN", "AXV-TEST BEGIN a b",
                    "AXV-TEST BEGIN  a", "AXV-TEST PASS", "AXV-TEST  PASS s.x",
                    "AXV-TEST END s pass=x fail=0 skip=0", "AXV-TEST END s pass=1 fail=0",
                    "AXV-TEST END s pass=0 pass=0 fail=0", "AXV-TEST END s pass=-1 fail=0 skip=0",
                    "AXV-TEST-X BEGIN s", "AXV-TEST\tBEGIN s"):
            r = P.parse(GOOD + bad + "\n")
            self.assertFalse(r.ok, bad)

    def test_lowercase_verb_rejected(self):
        self.assertFalse(P.parse(GOOD.replace("BEGIN", "begin")).ok)

    def test_multiple_suites_one_bad(self):
        t = GOOD + "AXV-TEST BEGIN net\nAXV-TEST PASS net.a\n"
        r = P.parse(t)
        self.assertFalse(r.ok)
        self.assertTrue(r.suites["fs"].ok)
        self.assertFalse(r.suites["net"].ok)

    def test_expect_suites(self):
        self.assertTrue(P.parse(GOOD, ["fs"]).ok)
        self.assertFalse(P.parse(GOOD, ["fs", "net"]).ok)

    def test_reason_with_spaces_and_trailing_space(self):
        t = GOOD.replace("no disk", "no disk  at all ")
        r = P.parse(t)
        self.assertTrue(r.ok)

    def test_does_not_mutate_across_calls(self):
        P.parse(GOOD); self.assertTrue(P.parse(GOOD).ok)

    def test_json_shape(self):
        d = P.parse(GOOD).to_dict()
        json.dumps(d)
        self.assertEqual(d["totals"], {"pass": 1, "fail": 0, "skip": 1})
        self.assertTrue(d["ok"])


class Judge(unittest.TestCase):
    def test_ok(self):
        v = P.judge("kernel v1\n" + GOOD, ["fs"], "kernel v1")
        self.assertTrue(v["ok"]); self.assertTrue(v["banner_seen"]); self.assertEqual(v["reasons"], [])

    def test_banner_missing(self):
        v = P.judge(GOOD, expect_banner="kernel v1")
        self.assertFalse(v["ok"]); self.assertFalse(v["banner_seen"])

    def test_no_banner_expected(self):
        v = P.judge(GOOD); self.assertTrue(v["ok"]); self.assertIsNone(v["banner_seen"])

    def test_missing_suite_and_failure_reasons(self):
        v = P.judge("AXV-TEST BEGIN s\n", ["zzz"])
        self.assertFalse(v["ok"]); self.assertTrue(v["reasons"]); json.dumps(v)

FIX = os.path.join(HERE, "parse_fixtures")


def fixture(name):
    with open(os.path.join(FIX, name), "rb") as f:
        return f.read()


class Ansi(unittest.TestCase):
    def test_fixture_a_crlf_and_clear_screen(self):
        r = P.parse(fixture("ansi_crlf_banner.log"))
        self.assertTrue(r.ok, r.all_problems())
        self.assertEqual(r.suites["t"].pass_n, 1)

    def test_fixture_b_every_marker_prefixed(self):
        r = P.parse(fixture("ansi_every_marker.log"))
        self.assertTrue(r.ok, r.all_problems())

    def test_banner_after_escape(self):
        v = P.judge(fixture("ansi_crlf_banner.log"), ["t"], "Axiovarn kernel booted")
        self.assertTrue(v["ok"] and v["banner_seen"])
        self.assertFalse(P.judge(fixture("ansi_crlf_banner.log"), expect_banner="Linux")["ok"])

    def test_banner_split_by_escape_inside(self):
        v = P.judge("Axiovarn \x1b[1mkernel\x1b[0m booted\n" + GOOD, expect_banner="Axiovarn kernel booted")
        self.assertTrue(v["banner_seen"])

    def test_osc_and_two_byte_escapes(self):
        for pre in ("\x1b]0;title\x07", "\x1b]0;title\x1b\\", "\x1bc", "\x1b[?25l", "\x1b[0m\x1b[1m", "\x1b[38;5;12m"):
            self.assertTrue(P.parse(GOOD.replace("AXV-TEST BEGIN", pre + "AXV-TEST BEGIN")).ok, repr(pre))

    def test_trailing_escape_ok(self):
        self.assertTrue(P.parse(GOOD.replace("END fs pass=1 fail=0 skip=1", "END fs pass=1 fail=0 skip=1\x1b[0m")).ok)

    def test_mid_line_marker_still_noise(self):
        for t in ("foo AXV-TEST BEGIN fs\n", "\x1b[0mfoo AXV-TEST BEGIN fs\n", "\x1b[0m AXV-TEST BEGIN fs\n"):
            self.assertFalse(P.parse(t).ok, repr(t))
            self.assertEqual(P.parse(t).marker_lines, 0, repr(t))
        # noise mid-line marker does not disturb an otherwise good log
        self.assertTrue(P.parse("foo AXV-TEST PASS fs.zzz\n" + GOOD).ok)

    def test_corrupted_marker_after_escape_still_rejected(self):
        for bad in ("\x1b[0mAXV-TEST-X BEGIN s", "\x1b[0mAXV-TEST BOGUS s", "\x1b[0mAXV-TEST END s pass=1 fail=0"):
            self.assertFalse(P.parse(GOOD + bad + "\n").ok, repr(bad))

    def test_escape_inside_marker_rejected(self):
        self.assertFalse(P.parse(GOOD.replace("fs.a", "fs.\x1b[0ma")).ok)
        self.assertFalse(P.parse(GOOD.replace("BEGIN fs", "BEGIN\x1b[0m fs")).ok)

    def test_truncated_escape_is_not_swallowed(self):
        self.assertFalse(P.parse("\x1b[").ok)
        self.assertFalse(P.parse("\x1b[0AXV-TEST BEGIN fs\n").ok)  # ESC[0A is a complete CSI? ensure no false marker
        self.assertFalse(P.parse("\x1b[").ok)

class RealUefiLog(unittest.TestCase):
    """parse_fixtures/uefi_limine_stub.log: real QEMU/OVMF/Limine serial capture (9 KB) of L06's stub
    kernel (copied unmodified from an L06-W03 run; contains no AXV-TEST markers). Limine redraws the
    terminal one character at a time with cursor-position sequences between characters."""

    def setUp(self):
        self.raw = fixture("uefi_limine_stub.log")

    def test_banner_found_raw_and_stripped(self):
        self.assertIn(b"Axiovarn kernel booted", self.raw)                        # intact on its line, no stripping needed
        self.assertIn("Axiovarn kernel booted", P.clean_text(self.raw))          # and after stripping
        self.assertTrue(P.judge(self.raw + GOOD.encode(), ["fs"], "Axiovarn kernel booted")["banner_seen"])

    def test_banner_only_visible_after_stripping(self):
        # Limine's own banner is drawn char by char with ESC[row;colH between characters.
        self.assertNotIn(b"Limine 12.9.4", self.raw)
        self.assertIn("Limine 12.9.4", P.clean_text(self.raw))
        self.assertTrue(P.judge(self.raw + GOOD.encode(), expect_banner="Limine 12.9.4")["banner_seen"])

    def test_missing_banner_in_real_log(self):
        self.assertFalse(P.judge(self.raw + GOOD.encode(), expect_banner="Linux version")["ok"])

    def test_log_without_markers_is_not_ok(self):
        r = P.parse(self.raw)
        self.assertEqual(r.marker_lines, 0)
        self.assertFalse(r.ok)

    def test_markers_after_real_console_noise(self):
        tail = "\x1b[010;001HAXV-TEST BEGIN t\r\n\x1b[011;001H\x1b[0mAXV-TEST PASS t.a\r\nAXV-TEST END t pass=1 fail=0 skip=0\r\n"
        v = P.judge(self.raw + tail.encode(), ["t"], "Axiovarn kernel booted")
        self.assertTrue(v["ok"], v["reasons"])

    def test_real_log_does_not_create_phantom_suites(self):
        self.assertEqual(P.parse(self.raw + GOOD.encode()).to_dict()["totals"], {"pass": 1, "fail": 0, "skip": 1})


class CLI(unittest.TestCase):
    def run_cli(self, text, *args):
        with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False) as f:
            f.write(text)
        try:
            return subprocess.run([sys.executable, os.path.join(HERE, "axv_parse.py"), *args, f.name],
                                  capture_output=True, text=True)
        finally:
            os.unlink(f.name)

    def test_exit_codes(self):
        self.assertEqual(self.run_cli(GOOD).returncode, 0)
        self.assertEqual(self.run_cli("AXV-TEST BEGIN s\n").returncode, 1)
        self.assertEqual(self.run_cli(GOOD, "--expect", "zzz").returncode, 1)

    def test_json_flag(self):
        p = self.run_cli(GOOD, "--json")
        self.assertEqual(p.returncode, 0)
        self.assertTrue(json.loads(p.stdout)["ok"])

    def test_missing_file(self):
        p = subprocess.run([sys.executable, os.path.join(HERE, "axv_parse.py"), "/nonexistent/x.log"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 2)


if __name__ == "__main__":
    unittest.main()
