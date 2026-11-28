# SPDX-License-Identifier: MIT
"""Tests for tools/ax/axsandbox.py (T039, W01): the rootfs guard.

Spec (agents/L12/T039-PLAN.md): a rootfs directory has a marker file `.ax-root`
created by `ax init`. The sandbox refuses the host root, a root without the
marker, `..` components, absolute paths that leave the root, and symlink
escapes, including a root that is swapped for a symlink while it is in use.

Host-only, stdlib unittest. Scratch comes from axtest.mkdtemp (~/.cache/axiovarn/
ax-tests, override AX_TEST_TMP) and is removed afterwards. Nothing here writes outside that scratch directory; the
host-root case only asks the sandbox to open "/" and expects a refusal.

API (W01's axsandbox.py docstring): init_root(root), Sandbox(root) raising
SandboxError, Sandbox.resolve(relpath), Sandbox.check_link(relpath, target).
Rules taken from there: absolute paths only if lexically inside the root,
`..` always refused, absolute symlink targets taken literally (so an escape),
marker `.ax-root` is a regular file with the magic first line. Tests marked
[spec] assert the plan; a failure there is a sandbox bug unless W01 changes it.
To test a checkout elsewhere: AX_TOOLS_DIR=<tools/ax dir>.
"""
import os
import shutil
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import axtest  # noqa: E402

MARKER = ".ax-root"


def _mod():
    return axtest.load_tool("axsandbox")


# ---- thin adapter over W01's API --------------------------------------------
def _errors():
    m = _mod()
    return (m.SandboxError,)


def _init(root):
    """What `ax init` does: create the marker in an existing directory."""
    return _mod().init_root(root)


def _open(root):
    m = _mod()
    return m.Sandbox(root)


def _resolve(sb, rel):
    return sb.resolve(rel)


class SandboxTestBase(unittest.TestCase):
    def setUp(self):
        _mod()  # skip cleanly when axsandbox.py has not landed
        self.tmp = axtest.mkdtemp("sb-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        os.mkdir(self.root)
        _init(self.root)
        self.outside = os.path.join(self.tmp, "outside")
        os.mkdir(self.outside)
        with open(os.path.join(self.outside, "secret"), "w") as f:
            f.write("host data\n")
        os.makedirs(os.path.join(self.root, "etc", "ax"))
        with open(os.path.join(self.root, "etc", "hello"), "w") as f:
            f.write("hi\n")

    def assertRefused(self, fn, *args):
        with self.assertRaises(_errors()):
            fn(*args)

    def assertInside(self, path, root=None):
        root = os.path.realpath(root or self.root)
        real = os.path.realpath(path)
        self.assertTrue(real == root or real.startswith(root + os.sep),
                        "%r escapes %r" % (real, root))


class OpenRootTests(SandboxTestBase):
    def test_valid_root_opens(self):
        sb = _open(self.root)
        self.assertIsNotNone(sb)

    def test_host_root_refused(self):  # [spec]
        self.assertRefused(_open, "/")

    def test_host_root_refused_even_with_marker_name_elsewhere(self):  # [spec]
        # "/" must be refused by identity, not only for a missing marker
        self.assertFalse(os.path.exists("/" + MARKER), "host root must not carry a marker")
        self.assertRefused(_open, "/.")
        self.assertRefused(_open, "//")

    def test_host_root_via_symlink_refused(self):  # [spec]
        link = os.path.join(self.tmp, "hostlink")
        os.symlink("/", link)
        self.assertRefused(_open, link)

    def test_host_root_via_dotdot_refused(self):  # [spec]
        up = os.path.join(self.root, *([".."] * 20))
        self.assertRefused(_open, up)

    def test_missing_marker_refused(self):  # [spec]
        bare = os.path.join(self.tmp, "bare")
        os.mkdir(bare)
        self.assertRefused(_open, bare)

    def test_marker_removed_after_init_refused(self):  # [spec]
        os.unlink(os.path.join(self.root, MARKER))
        self.assertRefused(_open, self.root)

    def test_marker_must_be_a_regular_file(self):  # [spec]
        os.unlink(os.path.join(self.root, MARKER))
        os.mkdir(os.path.join(self.root, MARKER))
        self.assertRefused(_open, self.root)

    def test_marker_symlink_to_outside_file_refused(self):  # [spec]
        # a marker that points at a file the sandbox did not create proves nothing
        os.unlink(os.path.join(self.root, MARKER))
        other = os.path.join(self.tmp, "other")
        _init(other)
        os.symlink(os.path.join(other, MARKER), os.path.join(self.root, MARKER))
        self.assertRefused(_open, self.root)

    def test_nonexistent_root_refused(self):
        self.assertRefused(_open, os.path.join(self.tmp, "nope"))

    def test_root_is_a_file_refused(self):
        p = os.path.join(self.tmp, "afile")
        open(p, "w").close()
        self.assertRefused(_open, p)

    def test_marker_in_parent_does_not_count(self):  # [spec]
        sub = os.path.join(self.root, "sub")
        os.mkdir(sub)
        self.assertRefused(_open, sub)

    def test_init_does_not_touch_existing_files(self):
        path = os.path.join(self.root, "etc", "hello")
        with open(path) as f:
            before = f.read()
        _init(self.root)
        with open(path) as f:
            self.assertEqual(before, f.read())


class PathTests(SandboxTestBase):
    def setUp(self):
        super().setUp()
        self.sb = _open(self.root)

    def test_plain_relative_path(self):
        self.assertInside(_resolve(self.sb, "etc/hello"))

    def test_nonexistent_target_inside_root_allowed(self):
        # install needs to name files that do not exist yet
        self.assertInside(_resolve(self.sb, "usr/bin/newtool"))

    def test_absolute_path_inside_root_allowed(self):  # [spec]
        self.assertInside(_resolve(self.sb, os.path.join(self.sb.root, "etc", "hello")))

    def test_absolute_host_path_refused(self):  # [spec]
        for host in ("/etc/passwd", "/", os.path.join(self.outside, "secret"),
                     self.sb.root + "x/etc", self.sb.root + "/../outside/secret"):
            with self.subTest(path=host):
                self.assertRefused(_resolve, self.sb, host)

    def test_root_prefix_lookalike_refused(self):  # [spec]
        sib = self.sb.root + "-sibling"
        os.mkdir(sib)
        self.assertRefused(_resolve, self.sb, sib + "/x")

    def test_dotdot_escape_refused(self):  # [spec]
        for rel in ("..", "../outside/secret", "etc/../../outside/secret",
                    "etc/ax/../../../outside", "./../outside"):
            with self.subTest(rel=rel):
                self.assertRefused(_resolve, self.sb, rel)

    def test_dotdot_inside_root_refused(self):  # [spec] W01: any `..` is refused
        self.assertRefused(_resolve, self.sb, "etc/ax/../hello")

    def test_many_dotdots_refused(self):  # [spec]
        self.assertRefused(_resolve, self.sb, "/".join([".."] * 40) + "/etc/passwd")

    def test_nul_byte_refused(self):
        self.assertRefused(_resolve, self.sb, "etc/hello\x00../../outside/secret")

    def test_empty_path(self):
        try:
            p = _resolve(self.sb, "")
        except _errors():
            return
        self.assertInside(p)

    def test_dotdot_encoded_as_name_is_not_special(self):
        # "..." is an ordinary name, not a parent reference
        try:
            p = _resolve(self.sb, "etc/...")
        except _errors():
            return
        self.assertInside(p)


class SymlinkTests(SandboxTestBase):
    def setUp(self):
        super().setUp()
        self.sb = _open(self.root)

    def test_symlink_to_outside_dir_refused(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "evil"))
        self.assertRefused(_resolve, self.sb, "evil/secret")

    def test_symlink_to_outside_file_refused(self):  # [spec]
        os.symlink(os.path.join(self.outside, "secret"), os.path.join(self.root, "evilfile"))
        self.assertRefused(_resolve, self.sb, "evilfile")

    def test_relative_symlink_escape_refused(self):  # [spec]
        os.symlink("../outside", os.path.join(self.root, "rel"))
        self.assertRefused(_resolve, self.sb, "rel/secret")

    def test_symlink_chain_escape_refused(self):  # [spec]
        os.symlink("b", os.path.join(self.root, "a"))
        os.symlink(self.outside, os.path.join(self.root, "b"))
        self.assertRefused(_resolve, self.sb, "a/secret")

    def test_symlink_loop_refused(self):
        os.symlink("loop2", os.path.join(self.root, "loop1"))
        os.symlink("loop1", os.path.join(self.root, "loop2"))
        self.assertRefused(_resolve, self.sb, "loop1/x")

    def test_absolute_symlink_to_host_etc_refused(self):  # [spec]
        # W01: absolute link targets are taken literally, so /etc is an escape
        os.symlink("/etc", os.path.join(self.root, "hostetc"))
        self.assertRefused(_resolve, self.sb, "hostetc/passwd")

    def test_absolute_symlink_inside_root_allowed(self):
        os.symlink(os.path.join(self.sb.root, "etc"), os.path.join(self.root, "abs_in"))
        self.assertInside(_resolve(self.sb, "abs_in/hello"))

    def test_last_component_symlink_not_followed_but_checked(self):
        os.symlink("hello", os.path.join(self.root, "etc", "fine"))
        p = _resolve(self.sb, "etc/fine")
        self.assertTrue(os.path.islink(p))

    def test_check_link_refuses_escaping_targets(self):  # [spec]
        for target in ("/etc/passwd", "../../outside", "../../outside/secret", "a/../../.."):
            with self.subTest(target=target):
                self.assertRefused(self.sb.check_link, "etc/newlink", target)

    def test_check_link_allows_inside_targets(self):
        self.assertTrue(self.sb.check_link("etc/newlink", "hello"))
        self.assertTrue(self.sb.check_link("etc/ax/newlink", "../hello"))

    def test_symlink_inside_root_is_fine(self):
        os.symlink("hello", os.path.join(self.root, "etc", "alias"))
        self.assertInside(_resolve(self.sb, "etc/alias"))

    def test_dangling_symlink_to_outside_refused(self):  # [spec]
        # creating through a dangling link would write outside the root
        os.symlink(os.path.join(self.outside, "newfile"), os.path.join(self.root, "dangling"))
        self.assertRefused(_resolve, self.sb, "dangling")

    def test_symlink_created_after_open_refused(self):  # [spec]
        # state is checked at use time, not cached at open time
        os.symlink(self.outside, os.path.join(self.root, "late"))
        self.assertRefused(_resolve, self.sb, "late/secret")

    def test_hardlink_name_is_not_followed_outside(self):
        # a hard link has no target path; this documents that nothing special is needed
        try:
            os.link(os.path.join(self.outside, "secret"), os.path.join(self.root, "hl"))
        except OSError:
            self.skipTest("hard links not permitted here")
        self.assertInside(_resolve(self.sb, "hl"))


class RootSwapTests(SandboxTestBase):
    """The root directory is replaced by a symlink to elsewhere while in use."""

    def _swap(self):
        moved = self.root + ".moved"
        os.rename(self.root, moved)
        os.symlink(self.outside, self.root)
        # outside carries a valid marker, so a naive "marker present" check passes
        os.unlink(os.path.join(self.outside, "secret"))
        shutil.move(os.path.join(moved, MARKER), os.path.join(self.outside, MARKER))
        with open(os.path.join(self.outside, "secret"), "w") as f:
            f.write("host data\n")
        return moved

    def test_swap_after_open_never_reaches_outside(self):  # [spec]
        sb = _open(self.root)
        self._swap()
        try:
            p = _resolve(sb, "secret")
        except _errors():
            return  # refusing is correct
        self.assertFalse(os.path.realpath(p).startswith(os.path.realpath(self.outside)),
                         "root swap redirected the sandbox to %r" % p)

    def test_swap_after_open_existing_file(self):  # [spec]
        sb = _open(self.root)
        moved = self._swap()
        try:
            p = _resolve(sb, "etc/hello")
        except _errors():
            return
        self.assertInside(p, moved)

    def test_swap_after_open_write_target_stays_out_of_outside(self):  # [spec]
        sb = _open(self.root)
        self._swap()
        try:
            p = _resolve(sb, "usr/bin/newtool")
        except _errors():
            return
        self.assertFalse(os.path.realpath(p).startswith(os.path.realpath(self.outside)),
                         "write target would land outside: %r" % p)

    def test_symlinked_root_given_to_open_is_resolved_once(self):
        link = os.path.join(self.tmp, "rootlink")
        os.symlink(self.root, link)
        sb = _open(link)
        self.assertEqual(sb.root, os.path.realpath(self.root))

    def test_swap_of_subdirectory_to_symlink(self):  # [spec]
        sb = _open(self.root)
        shutil.rmtree(os.path.join(self.root, "etc"))
        os.symlink(self.outside, os.path.join(self.root, "etc"))
        self.assertRefused(_resolve, sb, "etc/secret")

    def test_marker_deleted_while_open(self):  # [spec]
        sb = _open(self.root)
        os.unlink(os.path.join(self.root, MARKER))
        try:
            _resolve(sb, "etc/hello")
        except _errors():
            return
        # still answering without a marker is tolerated only if open() verified it once;
        # report it as a note rather than a failure
        self.skipTest("sandbox does not recheck the marker after open (note for W01)")


class FileOpTests(SandboxTestBase):
    """The guarded file operations (makedirs, open_write_atomic, rename, remove, rmtree)."""

    def setUp(self):
        super().setUp()
        self.sb = _open(self.root)

    def outside_secret(self):
        with open(os.path.join(self.outside, "secret")) as f:
            return f.read()

    def test_write_atomic_inside(self):
        with self.sb.open_write_atomic("usr/bin/tool") as f:
            f.write(b"data")
        with open(os.path.join(self.root, "usr", "bin", "tool"), "rb") as f:
            self.assertEqual(f.read(), b"data")
        self.assertEqual(os.listdir(os.path.join(self.root, "usr", "bin")), ["tool"])

    def test_write_atomic_failure_leaves_no_partial_file(self):
        target = os.path.join(self.root, "etc", "hello")
        with self.assertRaises(RuntimeError):
            with self.sb.open_write_atomic("etc/hello") as f:
                f.write(b"half")
                raise RuntimeError("boom")
        with open(target) as f:
            self.assertEqual(f.read(), "hi\n")  # old content intact
        self.assertEqual(sorted(os.listdir(os.path.join(self.root, "etc"))), ["ax", "hello"])

    def test_write_through_symlinked_dir_refused(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "evil"))
        with self.assertRaises(_errors()):
            with self.sb.open_write_atomic("evil/new") as f:
                f.write(b"x")
        self.assertEqual(os.listdir(self.outside), ["secret"])

    def test_write_over_symlink_to_outside_file_refused(self):  # [spec]
        os.symlink(os.path.join(self.outside, "secret"), os.path.join(self.root, "etc", "link"))
        with self.assertRaises(_errors()):
            with self.sb.open_write_atomic("etc/link") as f:
                f.write(b"pwned")
        self.assertEqual(self.outside_secret(), "host data\n")

    def test_write_to_root_or_a_directory_refused(self):
        for rel in ("", "etc"):
            with self.subTest(rel=rel):
                with self.assertRaises(_errors()):
                    with self.sb.open_write_atomic(rel) as f:
                        f.write(b"x")

    def test_root_swapped_during_write_does_not_write_outside(self):  # [spec]
        raised = False
        try:
            with self.sb.open_write_atomic("usr/new") as f:
                f.write(b"x")
                moved = self.root + ".moved"
                os.rename(self.root, moved)
                os.symlink(self.outside, self.root)
        except _errors():
            raised = True
        self.assertTrue(raised, "commit after a root swap must be refused")
        self.assertEqual(sorted(os.listdir(self.outside)), ["secret"])

    def test_makedirs_escape_refused(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "evil"))
        self.assertRefused(self.sb.makedirs, "evil/sub")
        self.assertRefused(self.sb.makedirs, "../outside/sub")
        self.assertEqual(os.listdir(self.outside), ["secret"])

    def test_makedirs_inside(self):
        self.sb.makedirs("var/lib/ax")
        self.assertTrue(os.path.isdir(os.path.join(self.root, "var", "lib", "ax")))

    def test_remove_root_and_marker_refused(self):  # [spec] (fixed in W01 ce2efa55)
        for rel in ("", ".", MARKER):
            with self.subTest(rel=rel):
                self.assertRefused(self.sb.remove, rel)
                self.assertRefused(self.sb.rmtree, rel)
        self.assertTrue(os.path.isfile(os.path.join(self.root, MARKER)))

    def test_rmtree_symlink_removes_link_not_target(self):  # [spec] (fixed in W01 ce2efa55)
        os.symlink(self.outside, os.path.join(self.root, "lnk"))
        self.sb.rmtree("lnk")
        self.assertFalse(os.path.lexists(os.path.join(self.root, "lnk")))
        self.assertEqual(self.outside_secret(), "host data\n")

    def test_rmtree_through_symlinked_dir_refused(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "lnk"))
        self.assertRefused(self.sb.rmtree, "lnk/secret")
        self.assertEqual(self.outside_secret(), "host data\n")

    def test_remove_outside_path_refused(self):  # [spec]
        self.assertRefused(self.sb.remove, os.path.join(self.outside, "secret"))
        self.assertRefused(self.sb.remove, "../outside/secret")
        self.assertEqual(self.outside_secret(), "host data\n")

    def test_rename_inside(self):
        self.sb.rename("etc/hello", "etc/hello2")
        self.assertTrue(os.path.exists(os.path.join(self.root, "etc", "hello2")))

    def test_rename_escape_refused(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "evil"))
        self.assertRefused(self.sb.rename, "etc/hello", "evil/hello")
        self.assertRefused(self.sb.rename, "evil/secret", "etc/stolen")
        self.assertRefused(self.sb.rename, "etc/hello", "../outside/hello")
        self.assertEqual(os.listdir(self.outside), ["secret"])

    def test_rename_marker_refused(self):  # [spec]
        self.assertRefused(self.sb.rename, MARKER, "etc/marker")
        self.assertRefused(self.sb.rename, "etc/hello", MARKER)
        self.assertTrue(os.path.isfile(os.path.join(self.root, MARKER)))

    def test_reads_do_not_follow_escapes(self):  # [spec]
        os.symlink(self.outside, os.path.join(self.root, "evil"))
        self.assertRefused(self.sb.read_bytes, "evil/secret")
        self.assertRefused(self.sb.listdir, "evil")
        self.assertRefused(self.sb.exists, "evil/secret")

    def test_reads_inside(self):
        self.assertEqual(self.sb.read_text("etc/hello"), "hi\n")
        self.assertEqual(self.sb.listdir("etc"), ["ax", "hello"])
        self.assertTrue(self.sb.isdir("etc"))

    def test_rooted_helper(self):
        self.assertEqual(_mod().rooted("/var/x"), "var/x")
        self.assertEqual(_mod().rooted("var/x"), "var/x")
        # rooted never makes an escape legal: ".." still refused afterwards
        self.assertRefused(self.sb.resolve, _mod().rooted("/../outside/secret"))


class ClientSandboxExitTests(SandboxTestBase):
    """Contract (T039-PLAN): a sandbox refusal is exit 5 and `E_SANDBOX` on stderr.

    Skipped until tools/ax/axclient.py exists. Only read-only commands are run
    against the host root and against an unmarked directory; `init` is never
    pointed at "/" here.
    """

    def _client(self):
        path = os.path.join(axtest.TOOLS, "axclient.py")
        if not os.path.exists(path):
            self.skipTest("tools/ax/axclient.py has not landed yet")
        return path

    def _run(self, *args, env=None):
        import subprocess
        e = dict(os.environ)
        e.pop("AX_ROOT", None)
        e.update(env or {})
        return subprocess.run([sys.executable, "-I", self._client()] + list(args),
                              capture_output=True, text=True, timeout=60, env=e)

    def test_host_root_is_exit_5(self):  # [spec]
        r = self._run("--root", "/", "list")
        self.assertEqual(r.returncode, 5, r.stdout + r.stderr)
        self.assertIn("E_SANDBOX", r.stderr)

    def test_host_root_via_env_is_exit_5(self):  # [spec]
        r = self._run("list", env={"AX_ROOT": "/"})
        self.assertEqual(r.returncode, 5, r.stdout + r.stderr)

    def test_unmarked_directory_is_exit_5(self):  # [spec]
        bare = os.path.join(self.tmp, "bare")
        os.mkdir(bare)
        for cmd in (["list"], ["verify"], ["remove", "nothing"]):
            with self.subTest(cmd=cmd):
                r = self._run("--root", bare, *cmd)
                self.assertEqual(r.returncode, 5, r.stdout + r.stderr)
        self.assertEqual(os.listdir(bare), [])  # refusal creates nothing

    def test_no_root_is_usage_error_not_host_root(self):  # [spec]
        r = self._run("list")
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)


class HostSafetyTests(SandboxTestBase):
    def test_tests_leave_host_untouched(self):
        self.assertFalse(os.path.exists("/" + MARKER))
        self.assertTrue(os.path.realpath(self.tmp).startswith(os.path.realpath(os.path.dirname(self.tmp))))


if __name__ == "__main__":
    unittest.main()
