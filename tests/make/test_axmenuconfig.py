"""Tests for scripts/axmenuconfig.py using a STUB axconfig (W03's real module is
not required). Covers list mode, edit logic, error exits, and a real pty run of
the curses UI. Run: python3 -m unittest tests/make/test_axmenuconfig.py"""
import io, os, pty, select, sys, time, types, unittest
from contextlib import redirect_stdout, redirect_stderr

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import axmenuconfig as m  # noqa: E402


class N:
    def __init__(self, kind, name=None, prompt=None, type=None, help="", children=None, dep=True, forced=False):
        self.kind, self.name, self.prompt, self.type, self.help = kind, name, prompt, type, help
        self.children, self.dep, self.forced = children or [], dep, forced


class StubCfg:
    def __init__(self):
        self.vals = {"DEBUG": False, "LOG_LEVEL": 3, "NAME": "ax", "HID": True, "FORCED": True}
        self.hid = N("config", "HID", "Hidden", "bool", dep=False)
        self.root = N("menu", None, "Top", children=[
            N("config", "DEBUG", "Debug", "bool", "debug help"),
            N("menu", None, "Sub", children=[N("config", "LOG_LEVEL", "Log level", "int")]),
            N("config", "NAME", "Name", "string"),
            self.hid,
            N("config", "FORCED", "Forced", "bool", forced=True),
            N("comment", None, "note"),
        ])
        self.modified = False
        self.saved = None

    def value(self, n): return self.vals[n]
    def visible(self, n): return n.dep
    def editable(self, n): return not n.forced
    def set(self, n, v):
        if n == "LOG_LEVEL" and not 0 <= v <= 9:
            raise ValueError("LOG_LEVEL out of range 0..9")
        self.vals[n] = v; self.modified = True
    def save(self, p):
        self.saved = p
        with open(p, "w") as f:
            f.write("".join("CONFIG_%s=%s\n" % kv for kv in sorted(self.vals.items())))
        self.modified = False


def install_stub(load):
    mod = types.ModuleType("axconfig")
    mod.KconfigError = type("KconfigError", (Exception,), {})
    mod.load = load
    sys.modules["axconfig"] = mod
    return mod


class T(unittest.TestCase):
    def test_list_mode_hides_invisible(self):
        out = io.StringIO(); m.list_mode(StubCfg(), out)
        s = out.getvalue()
        self.assertIn("CONFIG_DEBUG=n", s)
        self.assertIn("CONFIG_LOG_LEVEL=3", s)
        self.assertIn('CONFIG_NAME="ax"', s)
        self.assertNotIn("HID", s)

    def test_apply_key(self):
        c = StubCfg(); d, ll, f = c.root.children[0], c.root.children[1].children[0], c.root.children[4]
        self.assertIsNone(m.apply_key(c, d, "toggle")); self.assertTrue(c.vals["DEBUG"])
        self.assertIsNone(m.apply_key(c, ll, ("text", "0x5"))); self.assertEqual(c.vals["LOG_LEVEL"], 5)
        self.assertIn("range", m.apply_key(c, ll, ("text", "99")))
        self.assertIn("invalid", m.apply_key(c, ll, ("text", "abc")))
        self.assertIn("forced", m.apply_key(c, f, "toggle"))

    def test_main_no_tty_lists_and_does_not_write(self):
        install_stub(lambda k, c: StubCfg())
        o, e = io.StringIO(), io.StringIO()
        with redirect_stdout(o), redirect_stderr(e):
            rc = m.main(["--config", "/nonexistent/x", "--kconfig", "K"])
        self.assertEqual(rc, 0); self.assertIn("CONFIG_DEBUG", o.getvalue()); self.assertIn("no tty", e.getvalue())

    def test_main_load_error_exits_1(self):
        def bad(k, c): raise sys.modules["axconfig"].KconfigError("Kconfig:3: bad")
        install_stub(bad)
        e = io.StringIO()
        with redirect_stderr(e):
            rc = m.main(["--list"])
        self.assertEqual(rc, 1); self.assertIn("bad", e.getvalue())

    def test_curses_in_real_pty(self):
        """Drive the curses UI through a pty: toggle Debug, save, quit."""
        import tempfile
        d = tempfile.mkdtemp(); cfgp = os.path.join(d, ".config")
        # child: stub axconfig written to disk so the child process can import it
        stub = os.path.join(d, "axconfig.py")
        with open(stub, "w") as f:
            f.write("import sys\nsys.path.insert(0, %r)\n" % os.path.dirname(__file__))
            f.write("from test_axmenuconfig import StubCfg\nclass KconfigError(Exception): pass\n"
                    "def load(k, c): return StubCfg()\n")
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm"
            os.environ["PYTHONPATH"] = d
            os.execv(sys.executable, [sys.executable, "-c",
                     "import sys; sys.path.insert(0,%r); import axconfig; sys.modules['axconfig']=axconfig; "
                     "import axmenuconfig as m; sys.exit(m.main(['--config',%r]))" % (os.path.join(ROOT, "scripts"), cfgp)])
        def read(t=0.5):
            buf = b""; end = time.time() + t
            while time.time() < end:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    try: buf += os.read(fd, 4096)
                    except OSError: break
            return buf
        read(1.0)
        os.write(fd, b" "); read(0.3)   # toggle Debug
        os.write(fd, b"s"); read(0.3)   # save
        os.write(fd, b"q"); out = read(0.8)
        _, status = os.waitpid(pid, 0)
        self.assertEqual(os.WEXITSTATUS(status), 0, out)
        with open(cfgp) as fh:
            self.assertIn("CONFIG_DEBUG=True", fh.read())


if __name__ == "__main__":
    unittest.main()
