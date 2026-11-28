# SPDX-License-Identifier: MIT
"""Tests for scripts/axmenuconfig.py against the REAL scripts/axconfig.py (no stubs).
Needs scripts/axconfig.py in the same tree (owner L02-W03). Uses a small fixture
Kconfig, plus the repo's root Kconfig when present.
Run: cd tests/make && python3 -m unittest test_axmenuconfig"""
import io, os, pty, select, shutil, signal, subprocess, sys, tempfile, time, unittest
from contextlib import redirect_stdout, redirect_stderr

SCRIPTS = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "scripts")
sys.path.insert(0, SCRIPTS)
CACHE = os.path.expanduser('~/.cache/axiovarn/L02-W04')  # never /tmp (tmpfs)
os.makedirs(CACHE, exist_ok=True)
import axconfig  # noqa: E402
import axmenuconfig as m  # noqa: E402

FIXTURE = '''mainmenu "Test"
menu "Top"
config DEBUG
	bool "Debug"
	default n
	help
	  debug help text
config LEVEL
	int "Level"
	range 0 7
	default 6
config NAME
	string "Name"
	default "ax"
config BASE
	hex "Base"
	default 0x1000
config NEEDS_DEBUG
	bool "Needs debug"
	depends on DEBUG
config HIDDEN
	bool
	default y
config FORCER
	bool "Forcer"
	select FORCED
config FORCED
	bool "Forced"
endmenu
menu "Empty when no debug"
	depends on DEBUG
config INNER
	bool "Inner"
endmenu
'''


def mk(tmp, text=FIXTURE):
    k = os.path.join(tmp, "Kconfig")
    with open(k, "w") as f:
        f.write(text)
    return k


def find(cfg, name):
    return next(e for e in cfg.entries(show_all=True) if e.name == name)


class T(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(dir=CACHE)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.k = mk(self.d)
        self.cfg = axconfig.Config(axconfig.parse(self.k))

    def test_list_mode(self):
        out = io.StringIO(); m.list_mode(self.cfg, out); s = out.getvalue()
        self.assertIn("CONFIG_DEBUG=n", s); self.assertIn("CONFIG_LEVEL=6", s)
        self.assertIn('CONFIG_NAME="ax"', s); self.assertIn("CONFIG_BASE=0x1000", s)
        self.assertNotIn("NEEDS_DEBUG", s); self.assertNotIn("HIDDEN", s)
        self.assertNotIn("Empty when no debug", s); self.assertNotIn("INNER", s)

    def test_dependency_reveals(self):
        m.apply_edit(self.cfg, find(self.cfg, "DEBUG"), "toggle")
        out = io.StringIO(); m.list_mode(self.cfg, out); s = out.getvalue()
        self.assertIn("NEEDS_DEBUG", s); self.assertIn("Empty when no debug", s); self.assertIn("INNER", s)

    def test_apply_key(self):
        c = self.cfg
        self.assertIsNone(m.apply_edit(c, find(c, "DEBUG"), "toggle")); self.assertEqual(c.get("DEBUG"), "y")
        self.assertIsNone(m.apply_edit(c, find(c, "LEVEL"), ("text", "3"))); self.assertEqual(c.get("LEVEL"), 3)
        self.assertIn("range", m.apply_edit(c, find(c, "LEVEL"), ("text", "99")).lower()); self.assertEqual(c.get("LEVEL"), 3)
        self.assertTrue(m.apply_edit(c, find(c, "LEVEL"), ("text", "abc")))
        self.assertIsNone(m.apply_edit(c, find(c, "NAME"), ("text", "hello world"))); self.assertEqual(c.get_raw("NAME").strip('"'), "hello world")
        self.assertIsNone(m.apply_edit(c, find(c, "BASE"), ("text", "0xFF")))
        self.assertTrue(m.apply_edit(c, find(c, "BASE"), ("text", "zz")))
        m.apply_edit(c, find(c, "FORCER"), "toggle")
        self.assertIn("forced", m.apply_edit(c, find(c, "FORCED"), "toggle"))

    def run_main(self, args):
        o, e = io.StringIO(), io.StringIO()
        with redirect_stdout(o), redirect_stderr(e):
            rc = m.main(args)
        return rc, o.getvalue(), e.getvalue()

    def test_main_no_tty_lists_and_does_not_write(self):
        cfgp = os.path.join(self.d, ".config")
        rc, o, e = self.run_main(["--config", cfgp, "--kconfig", self.k])
        self.assertEqual(rc, 0); self.assertIn("CONFIG_DEBUG", o); self.assertIn("no tty", e)
        self.assertFalse(os.path.exists(cfgp))

    def test_main_errors_exit_1(self):
        rc, o, e = self.run_main(["--list", "--kconfig", os.path.join(self.d, "nope")])
        self.assertEqual(rc, 1); self.assertIn("axmenuconfig:", e)
        bad = mk(self.d, "config X\n\tbogus\n")
        rc, o, e = self.run_main(["--list", "--kconfig", bad])
        self.assertEqual(rc, 1)

    def test_subprocess_no_tty_does_not_hang(self):
        r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "axmenuconfig.py"), "--kconfig", self.k,
                            "--config", os.path.join(self.d, ".config")],
                           stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=20)
        self.assertEqual(r.returncode, 0); self.assertIn("CONFIG_DEBUG=n", r.stdout)

    def drive(self, kconfig, keys):
        """Run the curses UI in a real pty, send keys, return (exit status, output, .config text or None)."""
        cfgp = os.path.join(self.d, ".config")
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm"
            os.execv(sys.executable, [sys.executable, os.path.join(SCRIPTS, "axmenuconfig.py"),
                                      "--kconfig", kconfig, "--config", cfgp])
        def read(t):
            buf = b""; end = time.time() + t
            while time.time() < end:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    try: buf += os.read(fd, 4096)
                    except OSError: break
            return buf
        out = read(1.0)
        for k in keys:
            os.write(fd, k); out += read(0.3)
        out += read(0.5)
        for _ in range(50):
            r, status = os.waitpid(pid, os.WNOHANG)
            if r:
                break
            time.sleep(0.1)
        else:
            os.kill(pid, signal.SIGKILL); os.waitpid(pid, 0)
            self.fail("curses UI did not exit; last output: %r" % out[-400:])
        txt = None
        if os.path.exists(cfgp):
            with open(cfgp) as fh: txt = fh.read()
        return os.WEXITSTATUS(status), out.decode(errors="replace"), txt

    def test_curses_toggle_save_quit(self):
        rc, out, txt = self.drive(self.k, [b"\r", b" ", b"s", b"q"])
        self.assertEqual(rc, 0, out); self.assertIn("CONFIG_DEBUG=y", txt)

    def test_curses_edit_int_and_discard(self):
        # open menu Top, down to LEVEL, Enter, replace "6" with 3, Enter, then quit and discard
        rc, out, txt = self.drive(self.k, [b"\r", b"j", b"\r", b"\x7f", b"3", b"\r", b"q", b"d"])
        self.assertEqual(rc, 0, out); self.assertIsNone(txt)
        rc, out, txt = self.drive(self.k, [b"\r", b"j", b"\r", b"\x7f", b"3", b"\r", b"s", b"q"])
        self.assertEqual(rc, 0, out); self.assertIn("CONFIG_LEVEL=3", txt)

    def test_curses_real_root_kconfig(self):
        root = os.path.join(os.path.dirname(SCRIPTS), "Kconfig")
        if not os.path.exists(root):
            self.skipTest("no root Kconfig in this tree")
        rc, out, txt = self.drive(root, [b"s", b"q"])
        self.assertEqual(rc, 0, out); self.assertIn("CONFIG_", txt)


if __name__ == "__main__":
    unittest.main()
