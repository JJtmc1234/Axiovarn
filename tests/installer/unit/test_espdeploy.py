# SPDX-License-Identifier: MIT
"""Host tests for tools/installer/espdeploy.py. Image FILES only, scratch under ~/.cache/axiovarn/scratch.
Evidence level: host-tested (mtools, sgdisk, limine on files). No QEMU boot here."""
import os, shutil, subprocess, sys, tempfile, unittest, types, hashlib
import _paths  # unit-test helper: sets sys.path to tools/installer (and AXIOVARN_INSTALLER_TOOLS), scratch, no core dumps
import imgguard as G  # W04's module, a hard dependency of espdeploy: a missing module FAILS the import (never skips)
import espdeploy as e

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
SCRATCH = os.environ.get("AXIOVARN_SCRATCH", os.path.expanduser("~/.cache/axiovarn/scratch"))
EXPECT = ["EFI/BOOT/BOOTX64.EFI", "boot/kernel.elf", "boot/limine/limine-bios.sys", "boot/limine/limine.conf"]


def rd(path):
    with open(path, "rb") as f:
        return f.read()


def wr(path, data):
    with open(path, "wb") as f:
        f.write(data)


class T(unittest.TestCase):
    ORDER = "esp-first"

    def setUp(self):
        os.makedirs(SCRATCH, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="w02t.", dir=SCRATCH)
        self.img = os.path.join(self.d, "t.img")
        self.kernel = os.path.join(self.d, "k.elf")
        wr(self.kernel, b"\x7fELF" + b"fake kernel for host test only\n")
        self.conf = os.path.join(ROOT, "boot", "limine.conf")
        with open(self.img, "wb") as f:
            f.truncate(128 << 20)
        self.make_gpt(self.img)
        with open(self.img, "r+b") as f:
            f.seek(G.MARKER_OFFSET); f.write(G.IMAGE_MARKER)  # the exact marker mkimage stamps; writes need it
        self.setup_layout()

    def make_gpt(self, img):
        if self.ORDER == "esp-first":
            args = ["-n1:2048:+64M", "-c1:ESP", "-t1:EF00", "-n2:0:+1M", "-c2:BIOSBOOT", "-t2:EF02"]
        else:  # layout used by mkimage: BIOSBOOT at LBA 2048 (1 MiB), ESP after it
            args = ["-n1:2048:+1M", "-c1:BIOSBOOT", "-t1:EF02", "-n2:0:+64M", "-c2:ESP", "-t2:EF00"]
        subprocess.run(["sgdisk", "-o", *args, "-n3:0:+16M", "-c3:ROOT", img], check=True, capture_output=True)

    def setup_layout(self):
        parts = e.gpt_partitions(self.img)
        self.layout = types.SimpleNamespace(partitions=[
            dict(index=p["index"], name=p["name"], start_byte=p["start"], size_bytes=p["size"]) for p in parts], ident=None)
        self.esp = next(p for p in parts if p["name"] == "ESP")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def test_populate_files_and_content(self):
        self.assertEqual(sorted(e.populate_esp(self.img, self.layout, self.kernel, self.conf)), sorted(EXPECT))
        self.assertEqual(e.list_esp(self.img, self.esp["start"]), sorted(EXPECT))
        self.assertEqual(e.read_esp_file(self.img, self.esp["start"], "boot/kernel.elf"), rd(self.kernel))
        self.assertEqual(e.read_esp_file(self.img, self.esp["start"], "EFI/BOOT/BOOTX64.EFI"),
                         rd("/usr/share/limine/BOOTX64.EFI"))
        self.assertEqual(e.read_esp_file(self.img, self.esp["start"], "boot/limine/limine.conf"), rd(self.conf))

    def test_only_esp_range_and_gpt_untouched(self):
        sha = lambda a, b: hashlib.sha256(rd(self.img)[a:b]).hexdigest()
        size = os.path.getsize(self.img)
        before_head, before_tail = sha(0, self.esp["start"]), sha(self.esp["start"] + self.esp["size"], size)
        e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        self.assertEqual(before_head, sha(0, self.esp["start"]))
        self.assertEqual(before_tail, sha(self.esp["start"] + self.esp["size"], size))
        self.assertEqual(os.path.getsize(self.img), size)

    def test_bios_install_keeps_table_and_marker(self):
        e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        before = e.gpt_partitions(self.img)
        out = e.bios_install(self.img, self.layout)
        self.assertIn("successfully", out)
        self.assertEqual(before, e.gpt_partitions(self.img))
        with open(self.img, "rb") as f:
            mbr = f.read(512)
            f.seek(G.MARKER_OFFSET); marker = f.read(len(G.IMAGE_MARKER))
        self.assertEqual(mbr[510:512], b"\x55\xaa")
        self.assertNotEqual(mbr[:440], b"\x00" * 440)  # stage 1 present
        self.assertEqual(marker, G.IMAGE_MARKER)
        r = subprocess.run(["sgdisk", "-v", self.img], capture_output=True, text=True)
        self.assertIn("No problems found", r.stdout)

    def test_bios_install_refuses_non_biosboot_partition(self):
        bad = types.SimpleNamespace(partitions=[dict(index=3, name="BIOSBOOT", start_byte=0, size_bytes=0)], ident=None)
        with self.assertRaises(e.EspError):
            e.bios_install(self.img, bad)

    def test_refusals(self):
        for path in ("/dev/null", "/dev/zero", self.d, os.path.join(self.d, "nope.img")):
            with self.assertRaises(e.EspError, msg=path):
                e.populate_esp(path, self.layout, self.kernel, self.conf)
        link = os.path.join(self.d, "l.img"); os.symlink(self.img, link)
        with self.assertRaises(e.EspError):
            e.populate_esp(link, self.layout, self.kernel, self.conf)
        fifo = os.path.join(self.d, "f"); os.mkfifo(fifo)
        with self.assertRaises(e.EspError):
            e.populate_esp(fifo, self.layout, self.kernel, self.conf)

    def snap(self):
        return hashlib.sha256(rd(self.img)).hexdigest()

    def test_unmarked_file_is_never_written(self):
        """Fail-closed: a regular file without the image marker is refused by every writing entry point."""
        with open(self.img, "r+b") as f:
            f.seek(G.MARKER_OFFSET); f.write(b"\0" * len(G.IMAGE_MARKER))
        before = self.snap()
        with self.assertRaises(e.EspError):
            e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        with self.assertRaises(e.EspError):
            e.populate_esp_range(self.img, self.esp["start"], self.esp["size"], self.kernel, self.conf)
        with self.assertRaises(e.EspError):
            e.bios_install(self.img, self.layout)
        with self.assertRaises(e.EspError):
            e.bios_install_index(self.img, 2)
        self.assertEqual(before, self.snap())

    def test_cli_refuses_unmarked_file(self):
        with open(self.img, "r+b") as f:
            f.seek(G.MARKER_OFFSET); f.write(b"\0" * len(G.IMAGE_MARKER))
        before = self.snap()
        env = dict(os.environ, PYTHONPATH=os.pathsep.join(_paths.DIRS))
        tool = os.path.join(ROOT, "tools", "installer", "espdeploy.py")
        idx = str(self.esp["index"])
        r = subprocess.run([sys.executable, "-B", tool, self.img, "--esp-index", idx, "--kernel", self.kernel,
                            "--conf", self.conf], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("marker", r.stderr)
        self.assertEqual(before, self.snap())
        # and with the marker present the same command works
        with open(self.img, "r+b") as f:
            f.seek(G.MARKER_OFFSET); f.write(G.IMAGE_MARKER)
        r = subprocess.run([sys.executable, "-B", tool, self.img, "--esp-index", idx, "--kernel", self.kernel,
                            "--conf", self.conf], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_mtools_spec_injection_refused(self):
        evil = []
        for name in ("a@@b.img", "x@@1048576.img", ":evil.img"):
            pth = os.path.join(self.d, name) if not name.startswith(":") else name
            if not name.startswith(":"):
                shutil.copy(self.img, pth)
            evil.append(pth)
        before = self.snap()
        for pth in evil:
            for fn in (lambda p: e.populate_esp(p, self.layout, self.kernel, self.conf),
                       lambda p: e.bios_install(p, self.layout),
                       lambda p: e.list_esp(p, self.esp["start"]),
                       lambda p: e.read_esp_file(p, self.esp["start"], "limine.conf")):
                with self.assertRaises(e.EspError, msg=pth):
                    fn(pth)
        self.assertEqual(before, self.snap())

    def test_symlinked_parent_into_dev_refused(self):
        link = os.path.join(self.d, "devlink")
        os.symlink("/dev", link)  # only names /dev; nothing under it is opened
        for fn in (e.populate_esp, e.bios_install):
            with self.assertRaises(e.EspError):
                fn(os.path.join(link, "null"), self.layout, *( (self.kernel, self.conf) if fn is e.populate_esp else () ))

    def regpt(self, esp_mib):
        """Re-partition self.img with an ESP of ESP_MIB at LBA 2048+ (BIOSBOOT p1 1 MiB first), keep marker."""
        subprocess.run(["sgdisk", "-o", "-n1:2048:+1M", "-c1:BIOSBOOT", "-t1:EF02", f"-n2:0:+{esp_mib}M", "-c2:ESP",
                        "-t2:EF00", self.img], check=True, capture_output=True)
        return next(p for p in e.gpt_partitions(self.img) if p["name"] == "ESP")

    def test_esp_floor_34_mib_works_and_fsck_clean(self):
        with open(self.img, "r+b") as f:
            f.truncate(40 << 20)
        esp = self.regpt(34)
        self.assertEqual(esp["size"], 34 << 20)
        e.populate_esp_range(self.img, esp["start"], esp["size"], self.kernel, self.conf)
        self.assertEqual(sorted(e.list_esp(self.img, esp["start"])), sorted(EXPECT))
        self.assertEqual(e.read_esp_file(self.img, esp["start"], "boot/kernel.elf"), rd(self.kernel))  # byte-exact
        part = os.path.join(self.d, "esp34.bin")
        with open(self.img, "rb") as src, open(part, "wb") as dst:
            src.seek(esp["start"]); dst.write(src.read(esp["size"]))
        r = subprocess.run(["fsck.fat", "-n", part], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("68528 clusters", r.stdout)  # measured: 34 MiB -> 68528 clusters

    def spy_opens(self, target):
        """Run with os.open and builtins.open recording every open of TARGET (by name)."""
        import builtins
        seen = []
        real_os_open, real_open = os.open, builtins.open
        def os_open(path, flags, *a, **k):
            if isinstance(path, (str, bytes)) and os.fsdecode(path) == target:
                seen.append(("os.open", flags))
            return real_os_open(path, flags, *a, **k)
        def b_open(path, *a, **k):
            if isinstance(path, (str, bytes)) and os.fsdecode(path) == target:
                seen.append(("open", a))
            return real_open(path, *a, **k)
        os.open, builtins.open = os_open, b_open
        self.addCleanup(setattr, os, "open", real_os_open)
        self.addCleanup(setattr, builtins, "open", real_open)
        return seen, lambda: (setattr(os, "open", real_os_open), setattr(builtins, "open", real_open))

    def test_by_name_opens_are_o_path_only(self):
        """Every by-name open of the image (read-only functions too) is O_PATH, which opens nothing."""
        seen, restore = self.spy_opens(self.img)
        e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        e.bios_install(self.img, self.layout)
        e.gpt_partitions(self.img)
        e.list_esp(self.img, self.esp["start"])
        e.read_esp_file(self.img, self.esp["start"], "boot/kernel.elf")
        restore()
        self.assertTrue(seen)
        self.assertTrue(all(k == "os.open" and flags & e.O_PATH for k, flags in seen), seen)

    def test_non_regular_objects_are_never_opened(self):
        fifo = os.path.join(self.d, "f.img"); os.mkfifo(fifo)
        link = os.path.join(self.d, "l.img"); os.symlink(self.img, link)
        seen_f, restore_f = self.spy_opens(fifo)
        seen_l, restore_l = self.spy_opens(link)
        for path in (fifo, link):
            for fn in (lambda q: e.gpt_partitions(q), lambda q: e.list_esp(q, self.esp["start"]),
                       lambda q: e.read_esp_file(q, self.esp["start"], "limine.conf"),
                       lambda q: e.bios_install(q, self.layout),
                       lambda q: e.populate_esp(q, self.layout, self.kernel, self.conf)):
                with self.assertRaises(e.EspError, msg=path):
                    fn(path)
        restore_l(); restore_f()
        self.assertEqual((seen_f, seen_l), ([], []))

    def test_tools_act_on_the_checked_inode_not_the_name(self):
        """Swap the name for a decoy after the check: tools get /proc/self/fd/N, so the decoy is never written."""
        decoy = os.path.join(self.d, "decoy.img")
        with open(decoy, "wb") as f:
            f.truncate(128 << 20)
        decoy_sha = hashlib.sha256(rd(decoy)).hexdigest()
        with e._open_image(self.img, True, None, need_marker=True) as im:
            os.rename(self.img, self.img + ".orig")
            os.symlink(decoy, self.img)  # the NAME now leads to the decoy
            with self.assertRaises(e.EspError):  # recheck notices and refuses before any tool runs
                im.run(["true"])
            # even if a tool did run, it uses the fd path: mformat through im.path must hit the original inode
            r = subprocess.run(["mformat", "-i", f"{im.path}@@{self.esp['start']}", "-F", "-T",
                                str(self.esp["size"] // 512), "::"], pass_fds=(im.fd,), capture_output=True,
                               env=dict(os.environ, MTOOLS_SKIP_CHECK="1"))
            self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(decoy_sha, hashlib.sha256(rd(decoy)).hexdigest())
        self.assertNotEqual(self.snap_of(self.img + ".orig"), None)
        out = subprocess.run(["mdir", "-i", f"{self.img}.orig@@{self.esp['start']}", "::"], capture_output=True,
                             env=dict(os.environ, MTOOLS_SKIP_CHECK="1"))
        self.assertEqual(out.returncode, 0)  # the original image now carries the new FAT

    def snap_of(self, path):
        return hashlib.sha256(rd(path)).hexdigest()

    def test_cli_passes_ident_and_refuses_swap_between_steps(self):
        env = dict(os.environ, PYTHONPATH=os.pathsep.join(_paths.DIRS))
        tool = os.path.join(ROOT, "tools", "installer", "espdeploy.py")
        r = subprocess.run([sys.executable, "-B", tool, self.img, "--esp-index", str(self.esp["index"]),
                            "--kernel", self.kernel, "--conf", self.conf], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(e._fresh_ident(self.img), (os.stat(self.img).st_dev, os.stat(self.img).st_ino))
        ident = e._fresh_ident(self.img)
        shutil.copy(self.img, self.img + ".new"); os.replace(self.img + ".new", self.img)  # same bytes, new inode
        with self.assertRaises(e.EspError):
            e.populate_esp_range(self.img, self.esp["start"], self.esp["size"], self.kernel, self.conf, ident=ident)

    def test_non_regular_inputs_refused_without_hang_or_open(self):
        """FIFO, symlink, directory and device as kernel/conf/initramfs: refused, no hang, no open, image untouched."""
        import signal
        fifo = os.path.join(self.d, "k.fifo"); os.mkfifo(fifo)
        link = os.path.join(self.d, "k.link"); os.symlink(self.kernel, link)
        cfifo = os.path.join(self.d, "c.fifo"); os.mkfifo(cfifo)
        before = self.snap()
        seen, restore = self.spy_opens(fifo)
        seen_c, restore_c = self.spy_opens(cfifo)
        signal.signal(signal.SIGALRM, lambda *a: (_ for _ in ()).throw(AssertionError("HANG on non-regular input")))
        signal.alarm(20)
        try:
            for kernel, conf, extra in ((fifo, self.conf, None), (link, self.conf, None), (self.d, self.conf, None),
                                        ("/dev/null", self.conf, None), (self.kernel, cfifo, None),
                                        (self.kernel, self.conf, fifo), (self.kernel, self.conf, link)):
                with self.assertRaises(e.EspError, msg=(kernel, conf, extra)):
                    e.populate_esp(self.img, self.layout, kernel, conf, initramfs=extra)
        finally:
            signal.alarm(0)
            restore(); restore_c()
        self.assertTrue(all(flags & e.O_PATH for _, flags in seen + seen_c), (seen, seen_c))  # only O_PATH, if any
        self.assertEqual(before, self.snap())  # all inputs verified before the first write

    def test_inputs_are_read_through_verified_fds(self):
        """mcopy gets /proc/self/fd/N for sources: swapping the input NAME after the check cannot change the copy."""
        seen, restore = self.spy_opens(self.kernel)
        e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        restore()
        self.assertTrue(seen and all(k == "os.open" and flags & e.O_PATH for k, flags in seen), seen)  # by-name = O_PATH
        self.assertEqual(e.read_esp_file(self.img, self.esp["start"], "boot/kernel.elf"), rd(self.kernel))

    def test_esp_below_floor_refused(self):
        for mib in (33, 32):
            with open(self.img, "r+b") as f:
                f.truncate(40 << 20)
            esp = self.regpt(mib)
            before = self.snap()
            with self.assertRaises(e.EspError, msg=f"{mib} MiB"):
                e.populate_esp_range(self.img, esp["start"], esp["size"], self.kernel, self.conf)
            self.assertEqual(before, self.snap())

    def test_range_must_equal_gpt_esp_entry(self):
        before = self.snap()
        s, z = self.esp["start"], self.esp["size"]
        bios = next(p for p in self.layout.partitions if p["name"] == "BIOSBOOT")
        for off, size in ((0, z), (0, 100 << 20), (512, z), (s + (1 << 20), z - (1 << 20)),  # offset 0, inside gap, shifted
                          (s, z - 512), (bios["start_byte"], z)):  # wrong size / wrong partition
            with self.assertRaises(e.EspError, msg=(off, size)):
                e.populate_esp_range(self.img, off, size, self.kernel, self.conf)
        self.assertEqual(before, self.snap())
        with open(self.img, "rb") as f:  # GPT header and marker still intact
            f.seek(G.MARKER_OFFSET); self.assertEqual(f.read(len(G.IMAGE_MARKER)), G.IMAGE_MARKER)
            f.seek(512); self.assertEqual(f.read(8), b"EFI PART")

    def test_hostile_gpt_header_refused_without_big_read(self):
        import struct
        for n, esz in ((1 << 30, 128), (128, 1 << 20), (0, 128)):
            shutil.copy(self.img, self.img + ".h")
            with open(self.img + ".h", "r+b") as f:
                f.seek(512 + 80); f.write(struct.pack("<II", n, esz))
            with self.assertRaises(e.EspError, msg=(n, esz)):
                e.gpt_partitions(self.img + ".h")

    def test_leading_dash_and_relative_paths(self):
        cwd = os.getcwd()
        os.chdir(self.d)
        self.addCleanup(os.chdir, cwd)
        wr("-k.elf", b"\x7fELF dash kernel")
        shutil.copy(self.conf, "-c.conf")
        e.populate_esp("t.img", self.layout, "-k.elf", "-c.conf")
        self.assertEqual(e.read_esp_file(self.img, self.esp["start"], "boot/kernel.elf"), b"\x7fELF dash kernel")

    def test_tool_timeout_is_a_clean_error(self):
        real = subprocess.run
        def boom(cmd, **kw):
            raise subprocess.TimeoutExpired(cmd, 1)
        subprocess.run = boom
        try:
            with self.assertRaises(e.EspError) as c:
                e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        finally:
            subprocess.run = real
        self.assertIn("timed out", str(c.exception))

    def test_input_validation(self):
        notelf = os.path.join(self.d, "n"); wr(notelf, b"hello")
        with self.assertRaises(e.EspError):
            e.populate_esp(self.img, self.layout, notelf, self.conf)
        with self.assertRaises(e.EspError):
            e.populate_esp_range(self.img, 2048 * 512, 1 << 20, self.kernel, self.conf)  # too small
        with self.assertRaises(e.EspError):
            e.populate_esp_range(self.img, 100 << 20, 64 << 20, self.kernel, self.conf)  # past end
        with self.assertRaises(e.EspError):
            e.populate_esp(self.img, self.layout, self.kernel, os.path.join(self.d, "missing.conf"))
        with self.assertRaises(e.EspError):
            e.populate_esp(self.img, self.layout, self.kernel, self.conf, limine_dir=self.d)  # missing limine files
        with self.assertRaises(e.EspError):
            e.populate_esp(self.img, types.SimpleNamespace(partitions=[], ident=None), self.kernel, self.conf)


class TestBiosFirstOrder(T):
    """Same tests with the mkimage layout: p1 BIOSBOOT, p2 ESP (code must not assume ESP is p1)."""
    ORDER = "bios-first"


class TestImgguard(unittest.TestCase):
    """Real imgguard ident: succeeds on the created image, refused after a swap (imgguard is always importable)."""
    ORDER = "bios-first"

    def setUp(self):
        os.makedirs(SCRATCH, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="w02g.", dir=SCRATCH)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.img = os.path.join(self.d, "g.img")
        fd, self.ident = G.open_image_output(self.img)
        os.ftruncate(fd, 128 << 20)
        G.stamp_marker(fd)
        os.close(fd)
        T.make_gpt(self, self.img)
        parts = e.gpt_partitions(self.img)
        self.layout = types.SimpleNamespace(partitions=[
            dict(index=p["index"], name=p["name"], start_byte=p["start"], size_bytes=p["size"]) for p in parts], ident=self.ident)
        self.kernel = os.path.join(self.d, "k.elf")
        wr(self.kernel, b"\x7fELF fake")
        self.conf = os.path.join(ROOT, "boot", "limine.conf")

    def marker(self):
        with open(self.img, "rb") as f:
            f.seek(G.MARKER_OFFSET)
            return f.read(len(G.IMAGE_MARKER))

    def test_real_ident_succeeds_and_marker_exact(self):
        self.assertEqual(self.marker(), G.IMAGE_MARKER)
        e.populate_esp(self.img, self.layout, self.kernel, self.conf)
        e.bios_install(self.img, self.layout)
        self.assertEqual(self.marker(), G.IMAGE_MARKER)  # exact W04 marker, not redefined here
        self.assertEqual(G.IMAGE_MARKER, b"AXIOVARN-IMAGE-V1\n")

    def test_swapped_image_is_refused_before_any_tool_runs(self):
        os.rename(self.img, self.img + ".orig")
        with open(self.img, "wb") as f:  # new inode at the same path
            f.truncate(128 << 20)
        before = hashlib.sha256(rd(self.img)).hexdigest()
        for fn in (lambda: e.populate_esp(self.img, self.layout, self.kernel, self.conf),
                   lambda: e.bios_install(self.img, self.layout)):
            with self.assertRaises(e.EspError) as c:
                fn()
            self.assertRegex(str(c.exception), "ident mismatch|changed since creation")
        self.assertEqual(before, hashlib.sha256(rd(self.img)).hexdigest())  # swapped file untouched


if __name__ == "__main__":
    unittest.main()
