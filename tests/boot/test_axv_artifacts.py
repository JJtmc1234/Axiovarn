# SPDX-License-Identifier: MIT
import hashlib
import json
import os
import tempfile
import threading
import unittest
import axv_artifacts as A


class T(unittest.TestCase):
    def setUp(self):
        self.base = tempfile.mkdtemp()

    def test_layout_and_latest(self):
        d = A.new_run_dir(base=self.base)
        img = os.path.join(self.base, "img")
        with open(img, "wb") as f:
            f.write(b"abc")
        A.write_cmdline(d, ["qemu-system-x86_64", "-drive", "file=a b,readonly=on"])
        m = A.write_meta(d, image=img, accel="tcg")
        for f in A.FILES:
            self.assertTrue(os.path.exists(os.path.join(d, f)), f)
        self.assertEqual(m["image_sha256"],
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        with open(os.path.join(d, "meta.json")) as f:
            self.assertEqual(json.load(f)["accel"], "tcg")
        self.assertEqual(os.path.realpath(os.path.join(self.base, "latest")),
                         os.path.realpath(d))
        with open(os.path.join(d, "qemu.cmdline")) as f:
            self.assertIn("'file=a b,readonly=on'", f.read())

    def test_unique_dirs(self):
        ds = {A.new_run_dir(base=self.base) for _ in range(20)}
        self.assertEqual(len(ds), 20)

    def test_latest_follows_newest(self):
        latest = os.path.join(self.base, "latest")
        a = A.new_run_dir(base=self.base)
        self.assertEqual(os.path.realpath(latest), os.path.realpath(a))
        b = A.new_run_dir(base=self.base)
        self.assertNotEqual(os.path.realpath(a), os.path.realpath(b))
        self.assertEqual(os.path.realpath(latest), os.path.realpath(b))

    def test_init_existing_dir_leaves_latest_alone(self):
        d = os.path.join(self.base, "case1")
        os.mkdir(d)
        A.init_run_dir(d)
        self.assertTrue(os.path.exists(os.path.join(d, "serial.log")))
        self.assertFalse(os.path.lexists(os.path.join(self.base, "latest")))

    def test_cli_uses_env_run_dir(self):
        d = os.path.join(self.base, "case2")
        os.environ["AXV_RUN_DIR"] = d
        try:
            A.main(["init"])
            A.main(["meta"])
        finally:
            del os.environ["AXV_RUN_DIR"]
        self.assertTrue(os.path.exists(os.path.join(d, "meta.json")))

    def test_default_base(self):
        old = {k: os.environ.pop(k, None) for k in ("AXV_RUN_BASE", "AXV_BUILD")}
        try:
            self.assertTrue(A.default_base().endswith(os.path.join("build", "test-run")))
            os.environ["AXV_BUILD"] = self.base
            self.assertEqual(A.default_base(), os.path.join(self.base, "test-run"))
            os.environ["AXV_RUN_BASE"] = self.base + "/x"
            self.assertEqual(A.default_base(), self.base + "/x")
        finally:
            for k, v in old.items():
                os.environ.pop(k, None)
                if v is not None:
                    os.environ[k] = v

    def test_name_is_sanitized(self):
        d = A.new_run_dir("../../escape", self.base)
        self.assertEqual(os.path.dirname(os.path.realpath(d)), os.path.realpath(self.base))
        d = A.new_run_dir("a/b c", self.base)
        self.assertEqual(os.path.dirname(os.path.realpath(d)), os.path.realpath(self.base))

    def test_meta_contents(self):
        d = A.new_run_dir(base=self.base)
        img = os.path.join(self.base, "img")
        with open(img, "wb") as f:
            f.write(os.urandom(3 << 20))
        with open(img, "rb") as f:
            want = hashlib.sha256(f.read()).hexdigest()
        A.write_meta(d, image=img, accel="kvm")
        with open(os.path.join(d, "meta.json")) as f:
            m = json.load(f)
        self.assertEqual(m["image_sha256"], want)
        self.assertEqual(m["accel"], "kvm")
        self.assertIn(m["host_accel"], ("kvm", "tcg"))
        self.assertRegex(m["git_commit"], r"^[0-9a-f]{40}$")
        self.assertEqual(m["version"], A.VERSION)

    def test_concurrent_unique(self):
        out, lock = [], threading.Lock()

        def work():
            for _ in range(25):
                d = A.new_run_dir(base=self.base)
                with lock:
                    out.append(d)
        ts = [threading.Thread(target=work) for _ in range(8)]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        self.assertEqual(len(out), 200)
        self.assertEqual(len(set(out)), 200)

    def test_no_image(self):
        d = A.new_run_dir(base=self.base)
        self.assertIsNone(A.write_meta(d)["image_sha256"])


if __name__ == "__main__":
    unittest.main()
